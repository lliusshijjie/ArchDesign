#pragma once

#include "channel.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace timer_lab {

class AsyncLoop;

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;
using DurationMs = std::chrono::milliseconds;

struct TimerId {
    std::uint64_t sequence = 0;
};

struct TimerStats {
    std::size_t timerfd_reads = 0;
    std::size_t timerfd_resets = 0;
    std::size_t expired_callbacks = 0;
    std::size_t self_cancels = 0;
};

class TimerQueue {
public:
    explicit TimerQueue(AsyncLoop* loop);
    ~TimerQueue();

    TimerQueue(const TimerQueue&) = delete;
    TimerQueue& operator=(const TimerQueue&) = delete;

    TimerId addTimer(std::function<void()> cb, TimePoint when, DurationMs interval = DurationMs{0});
    void cancel(TimerId id);

    std::size_t activeCount() const { return owned_.size(); }
    const TimerStats& stats() const { return stats_; }

private:
    struct Timer {
        std::uint64_t sequence;
        TimePoint expiration;
        DurationMs interval;
        std::function<void()> callback;

        bool repeat() const { return interval.count() > 0; }
    };

    using Entry = std::pair<TimePoint, std::uint64_t>;

    void addTimerInLoop(std::uint64_t seq, std::function<void()> cb, TimePoint when, DurationMs interval);
    void cancelInLoop(std::uint64_t seq);
    void handleRead();
    std::vector<std::unique_ptr<Timer>> getExpired(TimePoint now);
    void reset(std::vector<std::unique_ptr<Timer>>& expired, TimePoint now);
    bool insert(std::unique_ptr<Timer> timer);
    void resetTimerfd(TimePoint when);
    void disarmTimerfd();

    AsyncLoop* loop_;
    int timer_fd_ = -1;
    reactor_lab::Channel timer_channel_;

    std::atomic<std::uint64_t> next_seq_{1};
    std::unordered_map<std::uint64_t, std::unique_ptr<Timer>> owned_;
    std::set<Entry> timers_;
    bool calling_expired_timers_ = false;
    std::unordered_set<std::uint64_t> canceling_timers_;
    TimerStats stats_;
};

} // namespace timer_lab
