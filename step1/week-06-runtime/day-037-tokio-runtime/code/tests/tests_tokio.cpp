// tests_tokio.cpp
//
// 验证 Waker 去重、TimerDriver、coop budget、BlockingPool、select! 取消与取消安全性。

#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_basic_task_poll_ready() {
    AsyncRuntime rt;
    bool ran = false;
    const TaskId id = rt.spawn("hello", [&](PollContext&) {
        ran = true;
        return PollStatus::Ready;
    });
    (void)rt.run_until_idle();
    check(ran && rt.task_status(id) == PollStatus::Ready, "task completed");
    check(rt.metrics().completed == 1, "completed metric");
}

void test_waker_park_and_wakeup() {
    AsyncRuntime rt;
    bool io_done = false;
    const TaskId id = rt.spawn("io_waiter", [&](PollContext& ctx) {
        if (!io_done) {
            ctx.rt.wait_io(ctx.self, 77);
            return PollStatus::Pending;
        }
        return PollStatus::Ready;
    });
    (void)rt.run_until_idle();
    check(rt.task_status(id) == PollStatus::Pending, "parked on IO");

    // 多次 wake 应去重。
    io_done = true;
    rt.notify_io(77);
    rt.wake(id);
    rt.wake(id);
    check(rt.ready_queue_size() == 1, "duplicate wakes deduped");
    (void)rt.run_until_idle();
    check(rt.task_status(id) == PollStatus::Ready, "resumed and finished");
}

void test_timer_driver_ordering() {
    AsyncRuntime rt;
    std::vector<int> order;
    auto spawn_sleep = [&](int label, Ms deadline) {
        bool armed = false;
        (void)rt.spawn("sleep", [&, label, deadline, armed](PollContext& ctx) mutable {
            if (!armed) {
                armed = true;
                ctx.rt.sleep_until(ctx.self, deadline);
                return PollStatus::Pending;
            }
            order.push_back(label);
            return PollStatus::Ready;
        });
    };
    spawn_sleep(3, 300);
    spawn_sleep(1, 100);
    spawn_sleep(2, 200);

    (void)rt.run_until_idle();
    rt.advance_time(150);
    (void)rt.run_until_idle();
    rt.advance_time(250);
    (void)rt.run_until_idle();
    rt.advance_time(350);
    (void)rt.run_until_idle();

    check(order == std::vector<int>({1, 2, 3}), "timers fired in deadline order");
}

void test_coop_budget_prevents_starvation() {
    AsyncRuntime rt(2);  // 每轮最多消耗 2 个 budget 单元
    int heavy_work = 0;
    bool light_ran_before_heavy_done = false;
    bool heavy_done = false;

    (void)rt.spawn("heavy", [&](PollContext& ctx) {
        while (heavy_work < 6) {
            if (!ctx.consume_budget()) return PollStatus::Pending;
            ++heavy_work;
        }
        heavy_done = true;
        return PollStatus::Ready;
    });
    (void)rt.spawn("light", [&](PollContext&) {
        light_ran_before_heavy_done = !heavy_done;
        return PollStatus::Ready;
    });

    (void)rt.run_until_idle();
    check(light_ran_before_heavy_done, "coop yield let light task run before heavy finished");
    check(heavy_done && rt.metrics().coop_yields >= 2, "coop yields recorded");
}

void test_blocking_pool_isolation() {
    AsyncRuntime rt(8, 2);
    bool bg_done = false;
    bool submitted = false;
    bool fast_done = false;

    const TaskId blocker = rt.spawn("blocker", [&](PollContext& ctx) {
        if (!submitted) {
            submitted = true;
            ctx.rt.spawn_blocking(ctx.self, 100, [&]() { bg_done = true; });
            return PollStatus::Pending;
        }
        return bg_done ? PollStatus::Ready : PollStatus::Pending;
    });
    (void)rt.spawn("fast", [&](PollContext&) {
        fast_done = true;
        return PollStatus::Ready;
    });

    (void)rt.run_until_idle();
    check(fast_done && !bg_done, "fast async task ran without waiting for blocking work");

    rt.advance_time(100);
    (void)rt.run_until_idle();
    check(bg_done && rt.task_status(blocker) == PollStatus::Ready, "blocking task woke waiter");
}

void test_blocking_pool_bounded_concurrency() {
    AsyncRuntime rt(8, 2);
    int done = 0;
    for (int i = 0; i < 5; ++i) {
        bool submitted = false;
        (void)rt.spawn("job", [&, submitted](PollContext& ctx) mutable {
            if (!submitted) {
                submitted = true;
                ctx.rt.spawn_blocking(ctx.self, 50, [&]() { ++done; });
                return PollStatus::Pending;
            }
            return PollStatus::Ready;
        });
    }
    (void)rt.run_until_idle();
    check(rt.blocking_pool().active_count() == 2, "at most 2 blocking jobs active");
    check(rt.blocking_pool().queued_count() == 3, "remaining 3 queued");
    check(rt.blocking_pool().max_active_observed() == 2, "concurrency cap enforced");
}

void test_channel_recv_cancel_safe() {
    AsyncRuntime rt;
    AsyncChannel<int> ch(4);
    check(ch.try_send(rt, 42), "sent 42");
    std::optional<int> received;

    // 先取消一次空等待分支，通道内的数据不应丢失。
    SelectRace race(
        SelectBranch{[](PollContext&) { return PollStatus::Ready; }, {}},
        SelectBranch{[&](PollContext& ctx) { return ch.poll_recv(ctx, received); }, {}});
    (void)rt.spawn("race", [&](PollContext& ctx) { return race.poll(ctx); });
    (void)rt.run_until_idle();
    check(race.winner() == 1 && !received.has_value(), "branch A won without popping channel");

    // 之后再次 recv 仍能拿到 42。
    (void)rt.spawn("recv", [&](PollContext& ctx) { return ch.poll_recv(ctx, received); });
    (void)rt.run_until_idle();
    check(received == 42, "channel value preserved across cancellation");
}

void test_select_cancels_loser() {
    AsyncRuntime rt;
    bool b_cancelled = false;
    SelectRace race(
        SelectBranch{[](PollContext&) { return PollStatus::Ready; }, {}},
        SelectBranch{[](PollContext&) { return PollStatus::Pending; },
                     [&]() { b_cancelled = true; }});
    (void)rt.spawn("select", [&](PollContext& ctx) { return race.poll(ctx); });
    (void)rt.run_until_idle();
    check(race.winner() == 1 && b_cancelled, "losing branch B dropped/cancelled");
}

void test_select_timeout_cancels_slow_op() {
    AsyncRuntime rt;
    bool slow_cancelled = false;
    bool timed_out = false;
    bool armed = false;

    const TaskId id = rt.spawn("with_timeout", [&](PollContext& ctx) {
        if (!armed) {
            armed = true;
            ctx.rt.sleep_until(ctx.self, 50);
            return PollStatus::Pending;
        }
        SelectRace race(
            SelectBranch{[&](PollContext& c) {
                             if (c.now_ms >= 50) {
                                 timed_out = true;
                                 return PollStatus::Ready;
                             }
                             return PollStatus::Pending;
                         },
                         {}},
            SelectBranch{[](PollContext&) { return PollStatus::Pending; },
                         [&]() { slow_cancelled = true; }});
        return race.poll(ctx);
    });

    (void)rt.run_until_idle();
    rt.advance_time(50);
    (void)rt.run_until_idle();
    check(timed_out && slow_cancelled && rt.task_status(id) == PollStatus::Ready,
          "timeout cancelled slow branch");
}

void test_unsafe_reader_loses_partial_data_on_cancel() {
    std::deque<char> stream = {'H', 'E', 'L'};  // 5 字节帧只到了前 3 字节
    UnsafeFrameReader reader;
    std::string frame;
    check(reader.poll_frame(stream, 5, frame) == PollStatus::Pending, "partial frame pending");
    reader.drop_on_cancel();  // 模拟 select! 另一分支就绪，drop 当前 future

    stream.push_back('L');
    stream.push_back('O');
    check(reader.poll_frame(stream, 5, frame) == PollStatus::Pending,
          "unsafe reader lost 'HEL' on cancel so 'LO' is incomplete!");
}

void test_cancel_safe_reader_preserves_buffer() {
    std::deque<char> stream = {'H', 'E', 'L'};
    std::string external_buf;
    std::string frame;
    CancelSafeFrameReader reader;
    check(reader.poll_frame(stream, 5, external_buf, frame) == PollStatus::Pending, "pending");

    // 即使重新构造 reader（模拟重新进入 select! 分支），外部缓冲仍保留 'HEL'。
    stream.push_back('L');
    stream.push_back('O');
    CancelSafeFrameReader reader2;
    check(reader2.poll_frame(stream, 5, external_buf, frame) == PollStatus::Ready, "completed");
    check(frame == "HELLO", "zero bytes lost across cancellation");
}

void test_task_set_structured_cancel() {
    AsyncRuntime rt;
    int drops = 0;
    {
        TaskSet set(rt);
        (void)set.spawn("ok", [](PollContext&) { return PollStatus::Ready; });
        (void)set.spawn("forever1", [](PollContext&) { return PollStatus::Pending; },
                        [&]() { ++drops; });
        (void)set.spawn("forever2", [](PollContext&) { return PollStatus::Pending; },
                        [&]() { ++drops; });
        (void)rt.run_until_idle();
        check(set.completed_count() == 1 && set.active_count() == 2, "2 still active");
    }  // 析构自动取消未完成子任务
    check(drops == 2, "structured concurrency cancelled all unfinished children");
}

void test_shutdown_drains_or_cancels() {
    AsyncRuntime rt;
    int cancelled = 0;
    (void)rt.spawn("p1", [](PollContext&) { return PollStatus::Pending; },
                   [&]() { ++cancelled; });
    (void)rt.spawn("p2", [](PollContext&) { return PollStatus::Pending; },
                   [&]() { ++cancelled; });
    (void)rt.run_until_idle();
    rt.shutdown_cancel_remaining();
    check(cancelled == 2 && rt.metrics().cancelled == 2, "shutdown cancelled pending tasks");
}

void test_end_to_end() {
    AsyncRuntime rt(4, 2);
    AsyncChannel<std::string> ch(4);
    std::optional<std::string> msg;
    bool prod_submitted = false;
    bool done = false;

    (void)rt.spawn("consumer", [&](PollContext& ctx) {
        if (ch.poll_recv(ctx, msg) == PollStatus::Ready) {
            done = true;
            return PollStatus::Ready;
        }
        return PollStatus::Pending;
    });
    (void)rt.spawn("producer", [&](PollContext& ctx) {
        if (!prod_submitted) {
            prod_submitted = true;
            ctx.rt.spawn_blocking(ctx.self, 20, [&]() { (void)ch.try_send(rt, "payload"); });
            return PollStatus::Pending;
        }
        return PollStatus::Ready;
    });

    (void)rt.run_until_idle();
    check(!done, "waiting on blocking producer");
    rt.advance_time(20);
    (void)rt.run_until_idle();
    check(done && msg == "payload", "end-to-end blocking -> channel -> async consumer");
}

}  // namespace archdesign::test
