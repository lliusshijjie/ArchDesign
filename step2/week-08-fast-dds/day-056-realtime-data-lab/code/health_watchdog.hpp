#pragma once

#include <cstdint>

class HealthWatchdog {
public:
    HealthWatchdog(int64_t deadline_ms, int64_t liveliness_lease_ms, int64_t start_ms = 0);

    void onSamplePublished(int64_t now_ms);
    void onHeartbeat(int64_t now_ms);
    void advanceTo(int64_t now_ms);

    int64_t deadlineMissed() const;
    int aliveCount() const;
    int notAliveCount() const;

private:
    int64_t deadline_ms_ = 100;
    int64_t liveliness_lease_ms_ = 400;
    int64_t last_sample_ms_ = 0;
    int64_t last_heartbeat_ms_ = 0;
    int64_t deadline_missed_ = 0;
    bool alive_ = true;
};
