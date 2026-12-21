#include "liveliness_monitor.hpp"

#include <stdexcept>

LivelinessMonitor::LivelinessMonitor(LivelinessKind kind, int64_t lease_duration_ms, int64_t start_ms)
    : kind_(kind), lease_duration_ms_(lease_duration_ms), last_assertion_ms_(start_ms)
{
    if (lease_duration_ms_ <= 0) {
        throw std::invalid_argument("lease_duration_ms must be positive");
    }
}

void LivelinessMonitor::renew(int64_t now_ms)
{
    last_assertion_ms_ = now_ms;
    if (!alive_) {
        alive_ = true;
        changed_.alive_count = 1;
        changed_.not_alive_count = 0;
        changed_.alive_count_change = +1;
        changed_.not_alive_count_change = -1;
    }
}

void LivelinessMonitor::onParticipantHeartbeat(int64_t now_ms)
{
    if (kind_ == LivelinessKind::Automatic || kind_ == LivelinessKind::ManualByParticipant) {
        renew(now_ms);
    }
}

void LivelinessMonitor::onTopicWrite(int64_t now_ms)
{
    renew(now_ms);
}

void LivelinessMonitor::assertManualLiveliness(int64_t now_ms)
{
    renew(now_ms);
}

LivelinessChangedStatus LivelinessMonitor::advanceTo(int64_t now_ms)
{
    changed_.alive_count_change = 0;
    changed_.not_alive_count_change = 0;
    lost_.total_count_change = 0;

    if (alive_ && now_ms >= last_assertion_ms_ + lease_duration_ms_) {
        alive_ = false;
        changed_.alive_count = 0;
        changed_.not_alive_count = 1;
        changed_.alive_count_change = -1;
        changed_.not_alive_count_change = +1;
        lost_.total_count += 1;
        lost_.total_count_change = 1;
    }
    return changed_;
}

LivelinessChangedStatus LivelinessMonitor::changedStatus() const
{
    return changed_;
}

LivelinessLostStatus LivelinessMonitor::lostStatus() const
{
    return lost_;
}

bool LivelinessMonitor::isAlive() const
{
    return alive_;
}
