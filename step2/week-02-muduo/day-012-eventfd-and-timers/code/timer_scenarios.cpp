#include "timer_scenarios.hpp"

#include "async_loop.hpp"
#include "timer_queue.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace timer_lab;

class LoopThread {
public:
    explicit LoopThread(int poll_timeout_ms)
        : thread_([this, poll_timeout_ms]() { threadFunc(poll_timeout_ms); }) {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this]() { return ready_; });
    }

    ~LoopThread() { stop(); }

    AsyncLoop* loop() const { return loop_; }
    TimerQueue* timers() const { return timers_; }

    void stop() {
        if (stopped_) {
            return;
        }
        stopped_ = true;
        if (loop_) {
            loop_->quit();
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    void threadFunc(int poll_timeout_ms) {
        AsyncLoop loop(poll_timeout_ms);
        TimerQueue timers(&loop);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            loop_ = &loop;
            timers_ = &timers;
            ready_ = true;
        }
        cv_.notify_one();
        loop.loop();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            timers_ = nullptr;
            loop_ = nullptr;
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    bool ready_ = false;
    bool stopped_ = false;
    AsyncLoop* loop_ = nullptr;
    TimerQueue* timers_ = nullptr;
    std::thread thread_;
};

std::int64_t to_ms(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
}

void print_list(std::string_view label, const std::vector<std::string>& items) {
    std::cout << label << "=[";
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i > 0) {
            std::cout << " -> ";
        }
        std::cout << items[i];
    }
    std::cout << ']';
}

bool scenario_wakeup_order() {
    const auto main_tid = std::this_thread::get_id();
    LoopThread lt(5000);
    AsyncLoop* loop = lt.loop();
    const auto loop_tid = loop->owner_thread_id();

    // Let the loop thread enter epoll_wait(5000ms) before posting cross-thread tasks.
    std::this_thread::sleep_for(std::chrono::milliseconds(15));

    std::mutex mu;
    std::condition_variable cv;
    std::vector<std::string> cross_order;
    bool all_ran_in_loop = true;

    const auto t_cross_start = Clock::now();
    for (const char* tag : {"cross-1", "cross-2", "cross-3"}) {
        loop->runInLoop([&, tag]() {
            std::lock_guard<std::mutex> lock(mu);
            all_ran_in_loop = all_ran_in_loop && (std::this_thread::get_id() == loop_tid);
            cross_order.emplace_back(tag);
            if (cross_order.size() == 3) {
                cv.notify_one();
            }
        });
    }
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return cross_order.size() == 3; });
    }
    const auto cross_latency_ms = to_ms(Clock::now() - t_cross_start);

    // Inside doPendingFunctors(), queueInLoop must wakeup even on the loop thread,
    // while same-thread runInLoop executes synchronously inline.
    std::vector<std::string> nested_order;
    bool nested_done = false;
    const auto t_nested_start = Clock::now();
    loop->runInLoop([&]() {
        nested_order.emplace_back("outer-start");
        loop->queueInLoop([&]() {
            std::lock_guard<std::mutex> lock(mu);
            nested_order.emplace_back("queued-next-iter");
            nested_done = true;
            cv.notify_one();
        });
        loop->runInLoop([&]() {
            nested_order.emplace_back("same-thread-inline");
        });
        nested_order.emplace_back("outer-end");
    });
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return nested_done; });
    }
    const auto nested_latency_ms = to_ms(Clock::now() - t_nested_start);

    const auto m = loop->metrics();
    lt.stop();

    print_list("cross_order", cross_order);
    std::cout << " cross_ms=" << cross_latency_ms << ' ';
    print_list("nested_order", nested_order);
    std::cout << " nested_ms=" << nested_latency_ms
              << " inline=" << m.run_inline_calls
              << " delegated=" << m.run_delegated_calls
              << " wakeup_writes=" << m.wakeup_writes
              << " wakeup_reads=" << m.wakeup_reads << '\n';

    const std::vector<std::string> expected_cross{"cross-1", "cross-2", "cross-3"};
    const std::vector<std::string> expected_nested{
        "outer-start", "same-thread-inline", "outer-end", "queued-next-iter"};
    return loop_tid != main_tid &&
           all_ran_in_loop &&
           cross_order == expected_cross &&
           nested_order == expected_nested &&
           cross_latency_ms < 500 &&
           nested_latency_ms < 500 &&
           m.run_inline_calls >= 1 &&
           m.wakeup_writes >= 2 &&
           m.wakeup_reads >= 2;
}

bool scenario_blocking_delay() {
    LoopThread lt(2000);
    AsyncLoop* loop = lt.loop();
    TimerQueue* tq = lt.timers();

    std::mutex mu;
    std::condition_variable cv;

    // Baseline: unblocked 25ms one-shot timer.
    bool base_done = false;
    std::int64_t base_delay_ms = -1;
    const auto base_deadline = Clock::now() + std::chrono::milliseconds(25);
    tq->addTimer([&]() {
        const auto fired = Clock::now();
        std::lock_guard<std::mutex> lock(mu);
        base_delay_ms = std::max<std::int64_t>(0, to_ms(fired - base_deadline));
        base_done = true;
        cv.notify_one();
    }, base_deadline);
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return base_done; });
    }

    // Blocking case: schedule 30ms & 60ms timers, then block loop thread for 120ms.
    bool block_started = false;
    bool post_done = false;
    std::size_t timers_fired = 0;
    std::int64_t early_delay_ms = -1;
    std::int64_t mid_delay_ms = -1;
    std::vector<std::string> events;

    loop->runInLoop([&]() {
        const auto t0 = Clock::now();
        const auto early_deadline = t0 + std::chrono::milliseconds(30);
        const auto mid_deadline = t0 + std::chrono::milliseconds(60);

        tq->addTimer([&, early_deadline]() {
            const auto fired = Clock::now();
            std::lock_guard<std::mutex> lock(mu);
            early_delay_ms = std::max<std::int64_t>(0, to_ms(fired - early_deadline));
            events.emplace_back("timer-early");
            ++timers_fired;
            cv.notify_all();
        }, early_deadline);

        tq->addTimer([&, mid_deadline]() {
            const auto fired = Clock::now();
            std::lock_guard<std::mutex> lock(mu);
            mid_delay_ms = std::max<std::int64_t>(0, to_ms(fired - mid_deadline));
            events.emplace_back("timer-mid");
            ++timers_fired;
            cv.notify_all();
        }, mid_deadline);

        {
            std::lock_guard<std::mutex> lock(mu);
            events.emplace_back("block-start");
            block_started = true;
            cv.notify_all();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        {
            std::lock_guard<std::mutex> lock(mu);
            events.emplace_back("block-end");
        }
    });

    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return block_started; });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    loop->queueInLoop([&]() {
        std::lock_guard<std::mutex> lock(mu);
        events.emplace_back("post-while-blocked");
        post_done = true;
        cv.notify_all();
    });

    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return post_done && timers_fired == 2; });
    }

    TimerStats tstats{};
    bool stats_ready = false;
    loop->runInLoop([&]() {
        std::lock_guard<std::mutex> lock(mu);
        tstats = tq->stats();
        stats_ready = true;
        cv.notify_all();
    });
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return stats_ready; });
    }
    lt.stop();

    std::cout << "base_delay_ms=" << base_delay_ms
              << " early_delay_ms=" << early_delay_ms
              << " mid_delay_ms=" << mid_delay_ms
              << " timerfd_reads=" << tstats.timerfd_reads
              << " timerfd_resets=" << tstats.timerfd_resets << ' ';
    print_list("events", events);
    std::cout << '\n';

    const std::vector<std::string> expected_events{
        "block-start", "block-end", "timer-early", "timer-mid", "post-while-blocked"};
    return base_delay_ms >= 0 &&
           base_delay_ms < 50 &&
           early_delay_ms >= 60 &&
           early_delay_ms > base_delay_ms &&
           mid_delay_ms >= 30 &&
           tstats.timerfd_reads >= 2 &&
           events == expected_events;
}

bool scenario_repeat_and_cancel() {
    LoopThread lt(1000);
    AsyncLoop* loop = lt.loop();
    TimerQueue* tq = lt.timers();

    std::mutex mu;
    std::condition_variable cv;

    // A) Repeating timer cancels itself on the 3rd firing.
    int rep_hits = 0;
    bool rep_done = false;
    TimerId rep_id{};
    rep_id = tq->addTimer([&]() {
        std::lock_guard<std::mutex> lock(mu);
        ++rep_hits;
        if (rep_hits == 3) {
            tq->cancel(rep_id);
            rep_done = true;
            cv.notify_one();
        }
    }, Clock::now() + std::chrono::milliseconds(20), DurationMs{20});
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return rep_done; });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // B) Cross-thread cancel before expiration prevents firing.
    bool canceled_fired = false;
    const TimerId cancel_id = tq->addTimer([&]() {
        std::lock_guard<std::mutex> lock(mu);
        canceled_fired = true;
    }, Clock::now() + std::chrono::milliseconds(80));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    tq->cancel(cancel_id);
    std::this_thread::sleep_for(std::chrono::milliseconds(110));

    // C) Two timers sharing the exact same expiration timestamp both fire.
    int same_count = 0;
    const auto shared_when = Clock::now() + std::chrono::milliseconds(25);
    tq->addTimer([&]() {
        std::lock_guard<std::mutex> lock(mu);
        ++same_count;
        if (same_count == 2) {
            cv.notify_one();
        }
    }, shared_when);
    tq->addTimer([&]() {
        std::lock_guard<std::mutex> lock(mu);
        ++same_count;
        if (same_count == 2) {
            cv.notify_one();
        }
    }, shared_when);
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return same_count == 2; });
    }

    // Query activeCount and stats safely on the loop thread before stopping.
    bool queried = false;
    std::size_t active_at_end = 999;
    TimerStats stats{};
    loop->runInLoop([&]() {
        std::lock_guard<std::mutex> lock(mu);
        active_at_end = tq->activeCount();
        stats = tq->stats();
        queried = true;
        cv.notify_one();
    });
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&]() { return queried; });
    }

    lt.stop();

    std::cout << "rep_hits=" << rep_hits
              << " self_cancels=" << stats.self_cancels
              << " canceled_fired=" << canceled_fired
              << " same_ts_fired=" << same_count
              << " active_at_end=" << active_at_end
              << " expired_callbacks=" << stats.expired_callbacks
              << " timerfd_reads=" << stats.timerfd_reads << '\n';

    return rep_hits == 3 &&
           stats.self_cancels == 1 &&
           !canceled_fired &&
           same_count == 2 &&
           active_at_end == 0;
}

} // namespace

bool run_timer_scenario(std::string_view name) {
    if (name == "wakeup-order") {
        return scenario_wakeup_order();
    }
    if (name == "blocking-delay") {
        return scenario_blocking_delay();
    }
    if (name == "repeat-cancel") {
        return scenario_repeat_and_cancel();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
