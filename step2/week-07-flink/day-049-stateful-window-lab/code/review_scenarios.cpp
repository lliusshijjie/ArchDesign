#include "review_scenarios.hpp"

#include "mini_flink_job.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

std::vector<LabEvent> buildWorkload()
{
    return {
        {0, "alice", 200, 10},
        {1, "bob", 300, 20},
        {0, "alice", 900, 15},
        {1, "alice", 800, 25},   // out of order for [0,1000)
        {0, "bob", 1200, 30},
        {1, "bob", 1300, 40},
        {0, "alice", 1500, 50},
        {1, "alice", 1600, 60},
        {0, "bob", 2200, 10},
        {1, "alice", 2200, 20},
    };
}

void loadWorkload(MiniFlinkJob& job)
{
    for (const auto& ev : buildWorkload()) {
        job.addEvent(ev);
    }
}

std::vector<WindowOutput> sortedOutputs(std::vector<WindowOutput> outputs)
{
    std::sort(outputs.begin(), outputs.end(), [](const WindowOutput& a, const WindowOutput& b) {
        if (a.start_ms != b.start_ms) return a.start_ms < b.start_ms;
        if (a.key != b.key) return a.key < b.key;
        if (a.is_late_update != b.is_late_update) return a.is_late_update < b.is_late_update;
        return a.sum < b.sum;
    });
    return outputs;
}

std::vector<WindowOutput> runGoldenBaseline()
{
    MiniFlinkJob golden(2, 2, 1000, 200, 300);
    loadWorkload(golden);
    golden.drainToEndOfStream();
    return sortedOutputs(golden.committedOutputs());
}

}  // namespace

int runOutOfOrderWindowBaselineScenario()
{
    MiniFlinkJob job(2, 2, 1000, 200, 300);
    loadWorkload(job);
    // Advance both partitions on both keys well past [0,1000)'s purge boundary (1299).
    job.addEvent({0, "alice", 2200, 5});
    job.addEvent({1, "bob", 2200, 5});
    // Add droppable very-late events after watermark advances far past [0,1000).
    job.addEvent({0, "alice", 200, 999});
    job.addEvent({1, "bob", 200, 888});
    job.drainToEndOfStream();

    // Deterministic KeyGroup routing across repeated queries.
    const int alice_slot = job.subtaskForKey("alice");
    require(alice_slot == job.subtaskForKey("alice"), "key routing must be deterministic");

    require(job.totalSideOutputCount() == 2, "very-late events must land in side output");

    // Verify [0,1000) for alice captured all 3 events (10 + 15 + 25 = 50) without dropped 999.
    bool found_alice_w0 = false;
    for (const auto& out : job.committedOutputs()) {
        if (out.key == "alice" && out.start_ms == 0 && !out.is_late_update) {
            require(out.sum == 50 && out.count == 3, "alice [0,1000) sum should be 50");
            found_alice_w0 = true;
        }
    }
    require(found_alice_w0, "missing alice [0,1000) emission");

    std::cout << "[day049 out-of-order] committed=" << job.committedOutputs().size()
              << " side_output=" << job.totalSideOutputCount() << "\n";
    return 0;
}

int runCrashAndRecoverE2EScenario()
{
    const auto golden = runGoldenBaseline();

    MiniFlinkJob job(2, 2, 1000, 200, 300);
    loadWorkload(job);

    // Process first 2 events from each partition, take checkpoint #1.
    job.stepPartition(0);
    job.stepPartition(1);
    job.stepPartition(0);
    job.stepPartition(1);
    const auto cp1 = job.triggerCheckpoint(LabCheckpointMode::Aligned, true, 1);
    require(cp1.checkpoint_id == 1, "expected cp1");

    // Advance further without checkpointing, then simulate hard crash.
    job.stepPartition(0);
    job.stepPartition(1);
    job.restoreFromLatestCheckpoint();
    require(job.abortedTxCount() == 1, "uncommitted active tx must abort on recovery");

    job.drainToEndOfStream();
    const auto actual = sortedOutputs(job.committedOutputs());
    require(actual == golden, "recovered outputs must match golden baseline exactly once");

    std::cout << "[day049 crash-recover] windows=" << actual.size()
              << " aborted_txs=" << job.abortedTxCount()
              << " exact_match=1\n";
    return 0;
}

int runSlowInputUnalignedCpScenario()
{
    const auto golden = runGoldenBaseline();

    MiniFlinkJob job(2, 2, 1000, 200, 300);
    loadWorkload(job);

    // Advance partition 0 fast while partition 1 lags behind.
    job.stepPartition(0);
    job.stepPartition(0);
    job.stepPartition(0);

    const auto cp_unaligned = job.triggerCheckpoint(LabCheckpointMode::Unaligned, true, 8);
    require(cp_unaligned.alignment_ticks == 0, "unaligned checkpoint must have 0 alignment ticks");
    require(cp_unaligned.inflight_persisted > 0, "unaligned checkpoint must persist in-flight records");

    // Crash after processing more events and restore from unaligned checkpoint.
    job.stepPartition(1);
    job.restoreFromLatestCheckpoint();
    job.drainToEndOfStream();

    const auto actual = sortedOutputs(job.committedOutputs());
    require(actual == golden, "unaligned recovery must match golden baseline exactly once");

    std::cout << "[day049 slow-unaligned] align_ticks=" << cp_unaligned.alignment_ticks
              << " inflight_persisted=" << cp_unaligned.inflight_persisted
              << " exact_match=1\n";
    return 0;
}

int runPostPreCommitCrashRecoveryScenario()
{
    const auto golden = runGoldenBaseline();

    MiniFlinkJob job(2, 2, 1000, 200, 300);
    loadWorkload(job);

    job.stepPartition(0);
    job.stepPartition(1);
    job.stepPartition(0);
    job.stepPartition(1);
    job.stepPartition(0);
    job.stepPartition(1);

    // Checkpoint completes and pre-commits sink tx, but CRASHES before notifyCheckpointComplete!
    const auto cp = job.triggerCheckpoint(LabCheckpointMode::Aligned, false, 2);
    require(!cp.notify_delivered, "notify must not have been delivered yet");

    // Restore commits cp.pre_committed_tx_id idempotently, replays tail, and commits final tx.
    job.restoreFromLatestCheckpoint();
    job.drainToEndOfStream();

    const auto actual = sortedOutputs(job.committedOutputs());
    require(actual == golden, "post-precommit crash recovery must match golden baseline exactly once");

    std::cout << "[day049 precommit-crash] recovered_cp=" << cp.checkpoint_id
              << " windows=" << actual.size()
              << " exact_match=1\n";
    return 0;
}

int runAllScenarios()
{
    if (runOutOfOrderWindowBaselineScenario() != 0) return 1;
    if (runCrashAndRecoverE2EScenario() != 0) return 1;
    if (runSlowInputUnalignedCpScenario() != 0) return 1;
    if (runPostPreCommitCrashRecoveryScenario() != 0) return 1;
    return 0;
}
