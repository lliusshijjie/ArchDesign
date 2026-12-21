#pragma once

#include "keyed_state_backend.hpp"
#include "state_types.hpp"
#include "timer_service.hpp"

#include <cstdint>
#include <vector>

class SessionProcessFunction {
public:
    explicit SessionProcessFunction(int64_t inactivity_timeout_ms);

    void processElement(const KeyedEvent& event);
    void scheduleHeartbeat(const std::string& key, int64_t processing_ts_ms);

    std::vector<TimerCallbackEvent> advanceWatermark(int64_t watermark_ms);
    std::vector<TimerCallbackEvent> advanceProcessingTime(int64_t now_ms);

    int64_t currentSumForKey(const std::string& key);
    std::vector<int64_t> currentEventsForKey(const std::string& key);
    void clearKey(const std::string& key);

    std::size_t pendingEventTimeTimers() const;
    std::size_t pendingProcessingTimeTimers() const;

    StateAndTimerSnapshot snapshot() const;
    void restore(const StateAndTimerSnapshot& snap);

private:
    static constexpr const char* kSumState = "sum";
    static constexpr const char* kEventsState = "events";
    static constexpr const char* kTimeoutState = "timeout_ts";

    int64_t inactivity_timeout_ms_ = 0;
    KeyedStateBackend backend_;
    InternalTimerService timers_;
};
