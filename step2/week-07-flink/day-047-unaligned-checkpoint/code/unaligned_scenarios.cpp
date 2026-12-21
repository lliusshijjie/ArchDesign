#include "unaligned_scenarios.hpp"

#include "unaligned_barrier_handler.hpp"

#include <iostream>
#include <set>
#include <stdexcept>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

void loadSkewedWorkload(UnalignedBarrierHandler& h)
{
    // Channel 0 delivers barrier #1 immediately, followed by post-barrier record.
    h.enqueueInput(0, ChannelItem::makeBarrier(1));
    h.enqueueInput(0, ChannelItem::makeRecord(10, "k", 100));

    // Channel 1 is backpressured with 3 pre-barrier records queued ahead of barrier #1.
    h.enqueueInput(1, ChannelItem::makeRecord(1, "k", 10));
    h.enqueueInput(1, ChannelItem::makeRecord(2, "k", 20));
    h.enqueueInput(1, ChannelItem::makeRecord(3, "k", 30));
    h.enqueueInput(1, ChannelItem::makeBarrier(1));
    h.enqueueInput(1, ChannelItem::makeRecord(4, "k", 40));

    h.enqueuePendingOutput(ChannelRecord{99, "out", 5});
}

}  // namespace

int runAlignedVsUnalignedTradeoffScenario()
{
    UnalignedBarrierHandler aligned(2, CheckpointMode::Aligned);
    UnalignedBarrierHandler unaligned(2, CheckpointMode::Unaligned);
    loadSkewedWorkload(aligned);
    loadSkewedWorkload(unaligned);

    // Aligned: poll ch0 barrier at t=0, then slowly drain ch1 until barrier arrives at t=4.
    aligned.pollChannel(0, 0);
    aligned.pollChannel(1, 1);
    aligned.pollChannel(1, 2);
    aligned.pollChannel(1, 3);
    aligned.pollChannel(1, 4);
    aligned.drainAll(5);

    // Unaligned: poll ch0 barrier at t=0 -> completes immediately, capturing in-flight data.
    unaligned.pollChannel(0, 0);
    require(unaligned.completedSnapshots().size() == 1, "unaligned snapshot must finish immediately");
    unaligned.drainAll(5);

    const auto& a_snap = aligned.completedSnapshots()[0];
    const auto& u_snap = unaligned.completedSnapshots()[0];

    require(u_snap.alignment_ticks < a_snap.alignment_ticks,
            "unaligned alignment ticks must be lower than aligned");
    require(u_snap.alignment_ticks == 0, "unaligned should complete on first barrier");
    require(a_snap.inflight_persisted == 0, "aligned persists zero in-flight records");
    require(u_snap.inflight_persisted == 4, "unaligned should persist 3 input + 1 output records");
    require(aligned.stateValue("k") == unaligned.stateValue("k") && aligned.stateValue("k") == 200,
            "both modes must produce identical final state");

    std::cout << "[day047 aligned-vs-unaligned] aligned_ticks=" << a_snap.alignment_ticks
              << " unaligned_ticks=" << u_snap.alignment_ticks
              << " unaligned_persisted=" << u_snap.inflight_persisted << "\n";
    return 0;
}

int runInflightChannelRecoveryScenario()
{
    UnalignedBarrierHandler task(2, CheckpointMode::Unaligned);
    loadSkewedWorkload(task);

    // Take unaligned checkpoint #1 on channel 0 barrier while ch1 has 3 in-flight records.
    task.pollChannel(0, 0);
    require(task.completedSnapshots().size() == 1, "expected unaligned snapshot #1");
    const UnalignedSnapshot snap = task.completedSnapshots()[0];

    // Crash and restore onto a fresh task instance.
    UnalignedBarrierHandler recovered(2, CheckpointMode::Unaligned);
    recovered.restoreFromSnapshot(snap);
    // Append only post-barrier records that were not yet consumed before snapshot.
    recovered.enqueueInput(0, ChannelItem::makeRecord(10, "k", 100));
    recovered.enqueueInput(1, ChannelItem::makeRecord(4, "k", 40));
    recovered.drainAll(1);

    require(recovered.stateValue("k") == 200, "recovered state must equal golden sum 200");

    // Verify zero loss and zero duplicates across recovered output sequences.
    std::set<int64_t> seen_seqs;
    for (const auto& out : recovered.emittedOutputs()) {
        require(seen_seqs.insert(out.seq).second, "duplicate output seq after recovery");
    }
    const std::set<int64_t> expected_seqs = {1, 2, 3, 4, 10, 99};
    require(seen_seqs == expected_seqs, "recovered output sequence set mismatch");

    std::cout << "[day047 inflight-recovery] recovered_sum=" << recovered.stateValue("k")
              << " unique_outputs=" << seen_seqs.size() << "\n";
    return 0;
}

int runAlignedTimeoutFallbackScenario()
{
    // Fast slow-channel delay (2 < timeout=3): stays aligned.
    UnalignedBarrierHandler fast(2, CheckpointMode::AlternatingWithTimeout, 3);
    fast.enqueueInput(0, ChannelItem::makeBarrier(1));
    fast.enqueueInput(1, ChannelItem::makeRecord(1, "v", 10));
    fast.enqueueInput(1, ChannelItem::makeBarrier(1));
    fast.pollChannel(0, 0);
    fast.checkTimeout(1);
    fast.pollChannel(1, 1);
    fast.pollChannel(1, 2);
    require(fast.completedSnapshots().size() == 1, "fast alternating cp should finish");
    require(!fast.completedSnapshots()[0].switched_to_unaligned, "should stay aligned");
    require(fast.completedSnapshots()[0].inflight_persisted == 0, "aligned persists 0");

    // Slow channel exceeds timeout (tick 3 >= timeout 3): switches mid-flight to unaligned.
    UnalignedBarrierHandler slow(2, CheckpointMode::AlternatingWithTimeout, 3);
    slow.enqueueInput(0, ChannelItem::makeBarrier(1));
    slow.enqueueInput(1, ChannelItem::makeRecord(1, "v", 10));
    slow.enqueueInput(1, ChannelItem::makeRecord(2, "v", 20));
    slow.enqueueInput(1, ChannelItem::makeBarrier(1));
    slow.pollChannel(0, 0);
    slow.checkTimeout(2);
    require(slow.completedSnapshots().empty(), "must not fallback before timeout");
    slow.checkTimeout(3);
    require(slow.completedSnapshots().size() == 1, "must switch and complete at timeout tick 3");
    require(slow.completedSnapshots()[0].switched_to_unaligned, "expected switched_to_unaligned=true");
    require(slow.completedSnapshots()[0].inflight_persisted == 2, "expected 2 persisted records");

    std::cout << "[day047 timeout-fallback] fast_switched=0 slow_switched=1 persisted="
              << slow.completedSnapshots()[0].inflight_persisted << "\n";
    return 0;
}

int runAllScenarios()
{
    if (runAlignedVsUnalignedTradeoffScenario() != 0) return 1;
    if (runInflightChannelRecoveryScenario() != 0) return 1;
    if (runAlignedTimeoutFallbackScenario() != 0) return 1;
    return 0;
}
