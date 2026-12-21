#include "health_watchdog.hpp"

#include <stdexcept>

HealthWatchdog::HealthWatchdog(int64_t deadline_ms, int64_t liveliness_lease_ms, int64_t start_ms)
    : deadline_ms_(deadline_ms),
      liveliness_lease_ms_(liveliness_lease_ms),
      last_sample_ms_(start_ms),
      last_heartbeat_ms_(start_ms)
{
    if (deadline_ms_ <= 0 || liveliness_lease_ms_ <= 0) {
        throw std::invalid_argument("watchdog periods must be positive");
    }
}

void HealthWatchdog::onSamplePublished(int64_t now_ms)
{
    last_sample_ms_ = now_ms;
    last_heartbeat_ms_ = now_ms;
    alive_ = true;
}

void HealthWatchdog::onHeartbeat(int64_t now_ms)
{
    // Heartbeat keeps entity alive, but does NOT reset data deadline cadence.
    last_heartbeat_ms_ = now_ms;
    alive_ = true;
}

void HealthWatchdog::advanceTo(int64_t now_ms)
{
    if (now_ms >= last_sample_ms_ + deadline_ms_) {
        const int64_t missed = (now_ms - last_sample_ms_) / deadline_ms_;
        last_sample_ms_ += missed * deadline_ms_;
        deadline_missed_ += missed;
    }
    if (alive_ && now_ms >= last_heartbeat_ms_ + liveliness_lease_ms_) {
        alive_ = false;
    }
}

int64_t HealthWatchdog::deadlineMissed() const
{
    return deadline_missed_;
}

int HealthWatchdog::aliveCount() const
{
    return alive_ ? 1 : 0;
}

int HealthWatchdog::notAliveCount() const
{
    return alive_ ? 0 : 1;
}
