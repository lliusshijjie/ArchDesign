#pragma once

#include "state_types.hpp"

#include <cstdint>
#include <functional>
#include <set>
#include <string>

class InternalTimerService {
public:
    using TimerHandler = std::function<void(TimerDomain domain, int64_t ts_ms, const std::string& key)>;

    void registerEventTimeTimer(const std::string& key, int64_t ts_ms);
    void deleteEventTimeTimer(const std::string& key, int64_t ts_ms);

    void registerProcessingTimeTimer(const std::string& key, int64_t ts_ms);
    void deleteProcessingTimeTimer(const std::string& key, int64_t ts_ms);

    std::size_t advanceWatermark(int64_t watermark_ms, const TimerHandler& on_timer);
    std::size_t advanceProcessingTime(int64_t now_ms, const TimerHandler& on_timer);

    std::size_t eventTimeTimerCount() const;
    std::size_t processingTimeTimerCount() const;

    TimerSnapshot snapshot() const;
    void restore(const TimerSnapshot& snap);

private:
    std::set<TimerKey> event_time_timers_;
    std::set<TimerKey> processing_time_timers_;
};
