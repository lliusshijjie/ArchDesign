#pragma once

#include "status_types.hpp"

#include <cstdint>

class LivelinessMonitor {
public:
    LivelinessMonitor(LivelinessKind kind, int64_t lease_duration_ms, int64_t start_ms = 0);

    // Renews lease only for Automatic and ManualByParticipant.
    void onParticipantHeartbeat(int64_t now_ms);

    // Renews lease for all kinds (writing a topic sample proves writer activity).
    void onTopicWrite(int64_t now_ms);

    // Explicit manual liveliness assertion (renews ManualByParticipant and ManualByTopic).
    void assertManualLiveliness(int64_t now_ms);

    LivelinessChangedStatus advanceTo(int64_t now_ms);

    LivelinessChangedStatus changedStatus() const;
    LivelinessLostStatus lostStatus() const;
    bool isAlive() const;

private:
    void renew(int64_t now_ms);

    LivelinessKind kind_ = LivelinessKind::Automatic;
    int64_t lease_duration_ms_ = 500;
    int64_t last_assertion_ms_ = 0;
    bool alive_ = true;

    LivelinessChangedStatus changed_{1, 0, 0, 0};
    LivelinessLostStatus lost_;
};
