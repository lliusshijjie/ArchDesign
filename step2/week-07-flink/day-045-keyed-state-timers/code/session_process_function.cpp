#include "session_process_function.hpp"

SessionProcessFunction::SessionProcessFunction(int64_t inactivity_timeout_ms)
    : inactivity_timeout_ms_(inactivity_timeout_ms)
{
}

void SessionProcessFunction::processElement(const KeyedEvent& event)
{
    backend_.setCurrentKey(event.key);
    const int64_t prev_sum = backend_.getInt64(kSumState, 0);
    backend_.updateInt64(kSumState, prev_sum + event.value);
    backend_.addToList(kEventsState, event.value);

    const int64_t old_timeout = backend_.getInt64(kTimeoutState, -1);
    const int64_t new_timeout = event.event_time_ms + inactivity_timeout_ms_;
    if (old_timeout >= 0 && new_timeout > old_timeout) {
        timers_.deleteEventTimeTimer(event.key, old_timeout);
        backend_.updateInt64(kTimeoutState, new_timeout);
        timers_.registerEventTimeTimer(event.key, new_timeout);
    } else if (old_timeout < 0) {
        backend_.updateInt64(kTimeoutState, new_timeout);
        timers_.registerEventTimeTimer(event.key, new_timeout);
    }
}

void SessionProcessFunction::scheduleHeartbeat(const std::string& key, int64_t processing_ts_ms)
{
    timers_.registerProcessingTimeTimer(key, processing_ts_ms);
}

std::vector<TimerCallbackEvent> SessionProcessFunction::advanceWatermark(int64_t watermark_ms)
{
    std::vector<TimerCallbackEvent> callbacks;
    timers_.advanceWatermark(watermark_ms, [&](TimerDomain domain, int64_t ts_ms, const std::string& key) {
        backend_.setCurrentKey(key);
        const int64_t sum = backend_.getInt64(kSumState, 0);
        const auto events = backend_.getList(kEventsState);
        callbacks.push_back(TimerCallbackEvent{domain, ts_ms, key, sum, events.size()});
        backend_.clearValue(kSumState);
        backend_.clearValue(kTimeoutState);
        backend_.clearList(kEventsState);
    });
    return callbacks;
}

std::vector<TimerCallbackEvent> SessionProcessFunction::advanceProcessingTime(int64_t now_ms)
{
    std::vector<TimerCallbackEvent> callbacks;
    timers_.advanceProcessingTime(now_ms, [&](TimerDomain domain, int64_t ts_ms, const std::string& key) {
        backend_.setCurrentKey(key);
        const int64_t sum = backend_.getInt64(kSumState, 0);
        const auto events = backend_.getList(kEventsState);
        callbacks.push_back(TimerCallbackEvent{domain, ts_ms, key, sum, events.size()});
    });
    return callbacks;
}

int64_t SessionProcessFunction::currentSumForKey(const std::string& key)
{
    backend_.setCurrentKey(key);
    return backend_.getInt64(kSumState, 0);
}

std::vector<int64_t> SessionProcessFunction::currentEventsForKey(const std::string& key)
{
    backend_.setCurrentKey(key);
    return backend_.getList(kEventsState);
}

void SessionProcessFunction::clearKey(const std::string& key)
{
    backend_.setCurrentKey(key);
    backend_.clearValue(kSumState);
    backend_.clearValue(kTimeoutState);
    backend_.clearList(kEventsState);
}

std::size_t SessionProcessFunction::pendingEventTimeTimers() const
{
    return timers_.eventTimeTimerCount();
}

std::size_t SessionProcessFunction::pendingProcessingTimeTimers() const
{
    return timers_.processingTimeTimerCount();
}

StateAndTimerSnapshot SessionProcessFunction::snapshot() const
{
    return StateAndTimerSnapshot{backend_.snapshot(), timers_.snapshot()};
}

void SessionProcessFunction::restore(const StateAndTimerSnapshot& snap)
{
    backend_.restore(snap.backend);
    timers_.restore(snap.timers);
}
