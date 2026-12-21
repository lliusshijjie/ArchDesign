#include "recovery_scenarios.hpp"

#include "checkpoint_coordinator.hpp"
#include "external_ledger.hpp"
#include "two_phase_commit_sink.hpp"

#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

std::vector<SourceEvent> sampleEvents()
{
    return {
        {0, "a", 10},
        {1, "b", 20},
        {2, "a", 30},
        {3, "b", 40},
        {4, "a", 50},
    };
}

std::vector<LedgerRecord> goldenLedger(const std::vector<SourceEvent>& events)
{
    std::vector<LedgerRecord> out;
    for (const auto& ev : events) {
        out.push_back(LedgerRecord{ev.offset, ev.key, ev.value});
    }
    return out;
}

}  // namespace

int runAtLeastOnceVsStateScenario()
{
    const auto events = sampleEvents();
    const auto golden = goldenLedger(events);

    ExternalLedger ledger;
    CheckpointCoordinator coordinator;
    std::map<std::string, int64_t> op_state;

    // Process offsets 0, 1 and checkpoint #1.
    for (std::size_t i = 0; i < 2; ++i) {
        op_state[events[i].key] += events[i].value;
        ledger.appendDirect(LedgerRecord{events[i].offset, events[i].key, events[i].value});
    }
    coordinator.completeCheckpoint(CompletedCheckpoint{1, 2, op_state, {}, true});

    // Process offset 2 (written directly to external store), then crash before cp #2.
    op_state[events[2].key] += events[2].value;
    ledger.appendDirect(LedgerRecord{events[2].offset, events[2].key, events[2].value});

    // Recover operator state from cp #1 and replay from offset 2.
    const auto cp = coordinator.latestCompleted().value();
    op_state = cp.operator_state;
    for (std::size_t i = cp.source_offset; i < events.size(); ++i) {
        op_state[events[i].key] += events[i].value;
        ledger.appendDirect(LedgerRecord{events[i].offset, events[i].key, events[i].value});
    }

    require(op_state["a"] == 90 && op_state["b"] == 60, "operator state should be exact");
    require(ledger.committedRecords().size() == golden.size() + 1,
            "direct non-2PC sink must duplicate offset 2 on replay");

    std::cout << "[day048 at-least-once] state_a=" << op_state["a"]
              << " ledger_rows=" << ledger.committedRecords().size()
              << " golden_rows=" << golden.size() << "\n";
    return 0;
}

int runTwoPhasePostPreCommitCrashScenario()
{
    const auto events = sampleEvents();
    const auto golden = goldenLedger(events);

    ExternalLedger ledger;
    CheckpointCoordinator coordinator;
    TwoPhaseCommitSink sink(ledger);
    sink.beginTransaction();

    // Checkpoint #1 completes normally.
    sink.invoke(LedgerRecord{events[0].offset, events[0].key, events[0].value});
    sink.invoke(LedgerRecord{events[1].offset, events[1].key, events[1].value});
    const auto tx1 = sink.preCommit(1);
    coordinator.completeCheckpoint(CompletedCheckpoint{1, 2, {}, {tx1}, false});
    require(sink.notifyCheckpointComplete(1) == 1, "expected tx1 committed");
    coordinator.markNotifyDelivered(1);

    // Checkpoint #2 completes at coordinator with pre-committed tx2, then CRASH BEFORE notify!
    sink.invoke(LedgerRecord{events[2].offset, events[2].key, events[2].value});
    const auto tx2 = sink.preCommit(2);
    coordinator.completeCheckpoint(CompletedCheckpoint{2, 3, {}, {tx2}, false});
    require(ledger.txState(tx2.tx_id) == SinkTxState::PreCommitted, "tx2 must be pre-committed");
    require(ledger.committedRecords().size() == 2, "tx2 must not be visible before commit");

    // Simulate restart: recover from cp #2 -> tx2 MUST be committed idempotently.
    TwoPhaseCommitSink recovered_sink(ledger);
    const auto cp2 = coordinator.latestCompleted().value();
    recovered_sink.recover(cp2);
    require(ledger.txState(tx2.tx_id) == SinkTxState::Committed, "tx2 must commit on recovery");

    // Replay remaining events from cp2.source_offset (3).
    for (std::size_t i = cp2.source_offset; i < events.size(); ++i) {
        recovered_sink.invoke(LedgerRecord{events[i].offset, events[i].key, events[i].value});
    }
    const auto tx3 = recovered_sink.preCommit(3);
    coordinator.completeCheckpoint(CompletedCheckpoint{3, events.size(), {}, {tx3}, false});
    require(recovered_sink.notifyCheckpointComplete(3) == 1, "expected tx3 committed");

    require(ledger.committedRecords() == golden, "final ledger must match golden truth exactly once");
    std::cout << "[day048 2pc-precommit-crash] committed=" << ledger.committedRecords().size()
              << " exact_match=1\n";
    return 0;
}

int runTwoPhaseAbortUncompletedScenario()
{
    const auto events = sampleEvents();
    const auto golden = goldenLedger(events);

    ExternalLedger ledger;
    CheckpointCoordinator coordinator;
    TwoPhaseCommitSink sink(ledger);
    sink.beginTransaction();

    // Checkpoint #1 completes normally for offsets 0, 1.
    sink.invoke(LedgerRecord{events[0].offset, events[0].key, events[0].value});
    sink.invoke(LedgerRecord{events[1].offset, events[1].key, events[1].value});
    const auto tx1 = sink.preCommit(1);
    coordinator.completeCheckpoint(CompletedCheckpoint{1, 2, {}, {tx1}, false});
    require(sink.notifyCheckpointComplete(1) == 1, "expected tx1 committed");
    coordinator.markNotifyDelivered(1);

    // Offset 2 written into open tx2, then CRASH BEFORE checkpoint #2 completes.
    const int64_t orphan_tx = sink.activeTxId();
    sink.invoke(LedgerRecord{events[2].offset, events[2].key, events[2].value});
    require(ledger.txState(orphan_tx) == SinkTxState::Open, "orphan tx should still be open");

    // Recover from cp #1: orphan_tx MUST be aborted, replay starts from offset 2.
    TwoPhaseCommitSink recovered_sink(ledger);
    const auto cp1 = coordinator.latestCompleted().value();
    recovered_sink.recover(cp1);
    require(ledger.txState(orphan_tx) == SinkTxState::Aborted, "orphan tx must be aborted");

    for (std::size_t i = cp1.source_offset; i < events.size(); ++i) {
        recovered_sink.invoke(LedgerRecord{events[i].offset, events[i].key, events[i].value});
    }
    const auto tx_final = recovered_sink.preCommit(2);
    coordinator.completeCheckpoint(CompletedCheckpoint{2, events.size(), {}, {tx_final}, false});
    require(recovered_sink.notifyCheckpointComplete(2) == 1, "expected tx_final committed");

    require(ledger.committedRecords() == golden, "final ledger must match golden truth exactly once");
    std::cout << "[day048 2pc-uncompleted-abort] aborted_tx=" << orphan_tx
              << " committed=" << ledger.committedRecords().size()
              << " exact_match=1\n";
    return 0;
}

int runAllScenarios()
{
    if (runAtLeastOnceVsStateScenario() != 0) return 1;
    if (runTwoPhasePostPreCommitCrashScenario() != 0) return 1;
    if (runTwoPhaseAbortUncompletedScenario() != 0) return 1;
    return 0;
}
