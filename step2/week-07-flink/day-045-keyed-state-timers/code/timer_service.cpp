#include "timer_service.hpp"

void InternalTimerService::registerEventTimeTimer(const std::string& key, int64_t ts_ms)
{
    event_time_timers_.insert(TimerKey{ts_ms, key});
}

void InternalTimerService::deleteEventTimeTimer(const std::string& key, int64_t ts_ms)
{
    event_time_timers_.erase(TimerKey{ts_ms, key});
}

void InternalTimerService::registerProcessingTimeTimer(const std::string& key, int64_t ts_ms)
{
    processing_time_timers_.insert(TimerKey{ts_ms, key});
}

void InternalTimerService::deleteProcessingTimeTimer(const std::string& key, int64_t ts_ms)
{
    processing_time_timers_.erase(TimerKey{ts_ms, key});
}

std::size_t InternalTimerService::advanceWatermark(int64_t watermark_ms, const TimerHandler& on_timer)
{
    std::size_t fired = 0;
    while (!event_time_timers_.empty() && event_time_timers_.begin()->timestamp_ms <= watermark_ms) {
        const TimerKey next = *event_time_timers_.begin();
        event_time_timers_.erase(event_time_timers_.begin());
        on_timer(TimerDomain::EventTime, next.timestamp_ms, next.key);
        ++fired;
    }
    return fired;
}

std::size_t InternalTimerService::advanceProcessingTime(int64_t now_ms, const TimerHandler& on_timer)
{
    std::size_t fired = 0;
    while (!processing_time_timers_.empty() && processing_time_timers_.begin()->timestamp_ms <= now_ms) {
        const TimerKey next = *processing_time_timers_.begin();
        processing_time_timers_.erase(processing_time_timers_.begin());
        on_timer(TimerDomain::ProcessingTime, next.timestamp_ms, next.key);
        ++fired;
    }
    return fired;
}

std::size_t InternalTimerService::eventTimeTimerCount() const
{
    return event_time_timers_.size();
}

std::size_t InternalTimerService::processingTimeTimerCount() const
{
    return processing_time_timers_.size();
}

TimerSnapshot InternalTimerService::snapshot() const
{
    return TimerSnapshot{event_time_timers_, processing_time_timers_};
}

void InternalTimerService::restore(const TimerSnapshot& snap)
{
    event_time_timers_ = snap.event_time_timers;
    processing_time_timers_ = snap.processing_time_timers;
}
