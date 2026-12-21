#include "barrier_scenarios.hpp"

#include "stateful_task.hpp"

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

int runSkewedBarrierAlignmentScenario()
{
    StatefulTask task(2);

    task.ingest(StreamItem::barrier(0, 1, 1));
    require(task.handler().isAligning(), "task should be aligning on checkpoint 1");
    require(task.handler().channelStats(0).blocked, "channel 0 must be blocked");

    // Post-barrier record on channel 0 must be buffered, NOT applied to snapshot #1.
    task.ingest(StreamItem::record(0, "k1", 100, 2));
    require(task.stateValue("k1") == 0, "post-barrier record must not leak into live state");
    require(task.handler().totalBufferedRecords() == 1, "expected 1 buffered record");

    // Pre-barrier records on channel 1 must still be applied before snapshot #1.
    task.ingest(StreamItem::record(1, "k1", 10, 3));
    task.ingest(StreamItem::record(1, "k2", 20, 4));
    require(task.stateValue("k1") == 10 && task.stateValue("k2") == 20,
            "pre-barrier records from unblocked channel 1 must apply immediately");

    // Barrier #1 from channel 1 finishes alignment, triggers snapshot, emits downstream, drains buffer.
    task.ingest(StreamItem::barrier(1, 1, 6));
    require(!task.handler().isAligning(), "alignment should finish after both barriers");
    require(task.completedSnapshots().size() == 1, "expected 1 completed snapshot");

    const auto& snap = task.completedSnapshots()[0];
    require(snap.checkpoint_id == 1, "wrong checkpoint id");
    require(snap.sums.at("k1") == 10 && snap.sums.at("k2") == 20,
            "snapshot #1 must capture exact pre-barrier cut");
    require(snap.alignment_ticks == 5, "expected alignment duration 5 ticks");
    require(snap.buffered_records == 1, "expected 1 buffered record during alignment");

    // Post-barrier record is drained immediately after snapshot.
    require(task.stateValue("k1") == 110 && task.stateValue("k2") == 20,
            "drained post-barrier record must now be reflected in live state");

    std::cout << "[day046 skewed-alignment] snap_k1=" << snap.sums.at("k1")
              << " live_k1=" << task.stateValue("k1")
              << " align_ticks=" << snap.alignment_ticks << "\n";
    return 0;
}

int runMultiChannelBroadcastScenario()
{
    StatefulTask task(3);
    task.ingest(StreamItem::record(0, "x", 5, 1));
    task.ingest(StreamItem::barrier(0, 1, 2));
    task.ingest(StreamItem::record(0, "x", 100, 3));
    task.ingest(StreamItem::record(1, "x", 10, 4));
    task.ingest(StreamItem::barrier(1, 1, 5));
    task.ingest(StreamItem::record(1, "x", 200, 6));
    require(task.emittedBarriers().empty(), "barrier must not emit before all 3 channels arrive");

    task.ingest(StreamItem::record(2, "x", 20, 7));
    task.ingest(StreamItem::barrier(2, 1, 9));

    require(task.emittedBarriers().size() == 1 && task.emittedBarriers()[0] == 1,
            "barrier #1 must emit downstream exactly once");
    const auto& snap = task.completedSnapshots()[0];
    require(snap.sums.at("x") == 35, "snapshot cut must be 5+10+20=35");
    require(snap.buffered_records == 2, "expected 2 buffered records");
    require(snap.alignment_ticks == 7, "expected alignment duration 9-2=7 ticks");
    require(task.stateValue("x") == 335, "final state must include drained records");

    std::cout << "[day046 multi-channel-broadcast] snap_x=" << snap.sums.at("x")
              << " emitted=" << task.emittedBarriers().size()
              << " buffered=" << snap.buffered_records << "\n";
    return 0;
}

int runNewerCheckpointSupersedesScenario()
{
    StatefulTask task(2);
    task.ingest(StreamItem::record(0, "a", 1, 1));
    task.ingest(StreamItem::barrier(0, 1, 2));
    task.ingest(StreamItem::record(0, "a", 10, 3));

    // Channel 1 skips checkpoint #1 and delivers checkpoint #2.
    task.ingest(StreamItem::record(1, "a", 2, 4));
    task.ingest(StreamItem::barrier(1, 2, 5));

    require(task.abortedCheckpoints().size() == 1 && task.abortedCheckpoints()[0] == 1,
            "checkpoint #1 must be aborted when newer barrier #2 arrives");
    require(task.completedSnapshots().empty(), "checkpoint #1 must not complete");
    require(task.handler().activeCheckpointId() == 2, "handler must switch to aligning #2");
    // Drained post-barrier #1 record (+10) must be applied before #2 completes.
    require(task.stateValue("a") == 13, "drained records from aborted #1 must be applied");

    task.ingest(StreamItem::barrier(0, 2, 7));
    require(task.completedSnapshots().size() == 1, "checkpoint #2 should complete");
    require(task.completedSnapshots()[0].checkpoint_id == 2, "expected completed checkpoint #2");
    require(task.completedSnapshots()[0].sums.at("a") == 13, "snapshot #2 state mismatch");

    std::cout << "[day046 newer-supersedes] aborted=1 completed="
              << task.completedSnapshots()[0].checkpoint_id
              << " snap_a=" << task.completedSnapshots()[0].sums.at("a") << "\n";
    return 0;
}

int runAllScenarios()
{
    if (runSkewedBarrierAlignmentScenario() != 0) return 1;
    if (runMultiChannelBroadcastScenario() != 0) return 1;
    if (runNewerCheckpointSupersedesScenario() != 0) return 1;
    return 0;
}
