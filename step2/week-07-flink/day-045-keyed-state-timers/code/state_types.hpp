#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

struct KeyedEvent {
    std::string key;
    int64_t event_time_ms = 0;
    int64_t value = 0;
};

enum class TimerDomain {
    EventTime,
    ProcessingTime
};

struct TimerKey {
    int64_t timestamp_ms = 0;
    std::string key;

    bool operator<(const TimerKey& other) const
    {
        if (timestamp_ms != other.timestamp_ms) {
            return timestamp_ms < other.timestamp_ms;
        }
        return key < other.key;
    }
};

struct TimerCallbackEvent {
    TimerDomain domain = TimerDomain::EventTime;
    int64_t timestamp_ms = 0;
    std::string key;
    int64_t session_sum = 0;
    std::size_t session_count = 0;
};

struct BackendSnapshot {
    std::map<std::string, int64_t> value_state;
    std::map<std::string, std::vector<int64_t>> list_state;
};

struct TimerSnapshot {
    std::set<TimerKey> event_time_timers;
    std::set<TimerKey> processing_time_timers;
};

struct StateAndTimerSnapshot {
    BackendSnapshot backend;
    TimerSnapshot timers;
};
