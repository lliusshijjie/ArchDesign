#include "state_scenarios.hpp"

#include "session_process_function.hpp"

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

int runKeyedStateIsolationScenario()
{
    SessionProcessFunction fn(1000);
    fn.processElement({"alice", 100, 10});
    fn.processElement({"bob", 150, 100});
    fn.processElement({"alice", 200, 25});
    fn.processElement({"bob", 250, 50});

    require(fn.currentSumForKey("alice") == 35, "alice sum mismatch");
    require(fn.currentSumForKey("bob") == 150, "bob sum mismatch");
    require(fn.currentEventsForKey("alice").size() == 2, "alice list size mismatch");
    require(fn.currentEventsForKey("bob").size() == 2, "bob list size mismatch");

    fn.clearKey("alice");
    require(fn.currentSumForKey("alice") == 0, "alice should be cleared");
    require(fn.currentEventsForKey("alice").empty(), "alice list should be cleared");
    require(fn.currentSumForKey("bob") == 150, "clearing alice must not affect bob");

    std::cout << "[day045 key-isolation] alice_after_clear=0 bob_sum=150\n";
    return 0;
}

int runTimerDedupAndCancelScenario()
{
    SessionProcessFunction fn(500);
    // Duplicate timeout for alice at ts=600 must deduplicate.
    fn.processElement({"alice", 100, 10});
    fn.processElement({"alice", 100, 20});
    require(fn.pendingEventTimeTimers() == 1, "duplicate timer for (alice, 600) must dedup");

    // Extending alice's session cancels 600 and registers 900.
    fn.processElement({"alice", 400, 30});
    require(fn.pendingEventTimeTimers() == 1, "old timer should be cancelled on extension");

    // Bob times out earlier at 700.
    fn.processElement({"bob", 200, 5});
    require(fn.pendingEventTimeTimers() == 2, "expected 2 active timers (bob=700, alice=900)");

    const auto fired = fn.advanceWatermark(1000);
    require(fired.size() == 2, "expected 2 timer callbacks");
    require(fired[0].key == "bob" && fired[0].timestamp_ms == 700 && fired[0].session_sum == 5,
            "bob should fire first");
    require(fired[1].key == "alice" && fired[1].timestamp_ms == 900 && fired[1].session_sum == 60,
            "alice should fire second with full sum=60");
    require(fn.currentSumForKey("alice") == 0 && fn.currentSumForKey("bob") == 0,
            "state should be cleared after session fire");

    std::cout << "[day045 timer-dedup] order=" << fired[0].key << "@" << fired[0].timestamp_ms
              << "," << fired[1].key << "@" << fired[1].timestamp_ms << "\n";
    return 0;
}

int runSnapshotAndProcTimerScenario()
{
    SessionProcessFunction fn(500);
    fn.processElement({"alice", 100, 15});
    fn.scheduleHeartbeat("alice", 250);
    require(fn.pendingProcessingTimeTimers() == 1, "expected 1 processing-time timer");

    const StateAndTimerSnapshot snap = fn.snapshot();

    // Mutate live state after snapshot.
    fn.processElement({"alice", 300, 999});
    fn.advanceProcessingTime(300);
    require(fn.currentSumForKey("alice") == 1014, "live state mutation failed");
    require(fn.pendingProcessingTimeTimers() == 0, "live proc timer should have fired");

    // Restore snapshot and confirm state + both timers are back.
    fn.restore(snap);
    require(fn.currentSumForKey("alice") == 15, "restored sum mismatch");
    require(fn.pendingEventTimeTimers() == 1, "restored event-time timer missing");
    require(fn.pendingProcessingTimeTimers() == 1, "restored proc-time timer missing");

    const auto hb = fn.advanceProcessingTime(250);
    require(hb.size() == 1 && hb[0].domain == TimerDomain::ProcessingTime && hb[0].session_sum == 15,
            "heartbeat timer mismatch after restore");
    // Heartbeat must not clear session state.
    require(fn.currentSumForKey("alice") == 15, "heartbeat should preserve session state");

    const auto et = fn.advanceWatermark(600);
    require(et.size() == 1 && et[0].domain == TimerDomain::EventTime && et[0].session_sum == 15,
            "event-time timer mismatch after restore");

    std::cout << "[day045 snapshot-proc-timer] restored_sum=15 hb_fired=1 et_fired=1\n";
    return 0;
}

int runAllScenarios()
{
    if (runKeyedStateIsolationScenario() != 0) return 1;
    if (runTimerDedupAndCancelScenario() != 0) return 1;
    if (runSnapshotAndProcTimerScenario() != 0) return 1;
    return 0;
}
