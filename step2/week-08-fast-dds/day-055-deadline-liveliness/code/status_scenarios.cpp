#include "status_scenarios.hpp"

#include "deadline_monitor.hpp"
#include "liveliness_monitor.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

}  // namespace

int runStopPublishingScenario()
{
    DeadlineMonitor deadline(100, 0);
    LivelinessMonitor liveliness(LivelinessKind::Automatic, 500, 0);

    // Writer stays alive (participant heartbeats continue), but stops publishing samples at t=0.
    liveliness.onParticipantHeartbeat(150);
    const auto dl1 = deadline.advanceTo(150);
    const auto lv1 = liveliness.advanceTo(150);
    require(dl1.total_count == 1 && lv1.alive_count == 1 && lv1.not_alive_count == 0,
            "at t=150 only deadline must miss");

    liveliness.onParticipantHeartbeat(250);
    const auto dl2 = deadline.advanceTo(250);
    const auto lv2 = liveliness.advanceTo(250);
    require(dl2.total_count == 2, "expected 2 deadline misses by t=250");
    require(lv2.alive_count == 1 && lv2.not_alive_count == 0,
            "liveliness must remain alive while heartbeats arrive");
    require(liveliness.lostStatus().total_count == 0, "liveliness must not be lost");

    std::cout << "[day055 stop-publish] deadline_missed=" << dl2.total_count
              << " liveliness_alive=" << lv2.alive_count << "\n";
    return 0;
}

int runProcessCrashScenario()
{
    DeadlineMonitor deadline(100, 0);
    LivelinessMonitor liveliness(LivelinessKind::Automatic, 500, 0);

    // Last sample and heartbeat at t=100, then writer crashes.
    deadline.onSample(100);
    liveliness.onTopicWrite(100);

    // At t=200: deadline expires first, liveliness still alive.
    const auto dl = deadline.advanceTo(200);
    const auto lv_early = liveliness.advanceTo(200);
    require(dl.total_count == 1 && lv_early.alive_count == 1,
            "deadline must fire before liveliness lease expires");

    // At t=600: liveliness lease (100 + 500) expires.
    const auto lv_crash = liveliness.advanceTo(600);
    require(lv_crash.alive_count == 0 && lv_crash.not_alive_count == 1,
            "liveliness must flip to not-alive on crash");
    require(lv_crash.alive_count_change == -1 && lv_crash.not_alive_count_change == +1,
            "liveliness delta mismatch");
    require(liveliness.lostStatus().total_count == 1, "expected liveliness_lost=1");

    std::cout << "[day055 process-crash] deadline_at=200 liveliness_lost_at=600\n";
    return 0;
}

int runManualByTopicLivelinessScenario()
{
    LivelinessMonitor liveliness(LivelinessKind::ManualByTopic, 200, 0);

    // Participant heartbeat MUST NOT renew ManualByTopic lease.
    liveliness.onParticipantHeartbeat(150);
    const auto lv_expired = liveliness.advanceTo(200);
    require(lv_expired.alive_count == 0 && lv_expired.not_alive_count == 1,
            "ManualByTopic must expire even if participant heartbeats arrive");

    // Writing a topic sample or asserting manual liveliness restores alive status.
    liveliness.onTopicWrite(250);
    const auto lv_recovered = liveliness.changedStatus();
    require(lv_recovered.alive_count == 1 && lv_recovered.alive_count_change == +1 &&
                lv_recovered.not_alive_count == 0,
            "topic write must restore ManualByTopic liveliness");

    std::cout << "[day055 manual-by-topic] heartbeat_ignored=1 recovered_by_write=1\n";
    return 0;
}

int runAllScenarios()
{
    if (runStopPublishingScenario() != 0) return 1;
    if (runProcessCrashScenario() != 0) return 1;
    if (runManualByTopicLivelinessScenario() != 0) return 1;
    return 0;
}
