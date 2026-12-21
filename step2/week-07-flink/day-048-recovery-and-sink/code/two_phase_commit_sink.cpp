#include "two_phase_commit_sink.hpp"

#include <set>
#include <stdexcept>

TwoPhaseCommitSink::TwoPhaseCommitSink(ExternalLedger& ledger)
    : ledger_(ledger)
{
}

void TwoPhaseCommitSink::beginTransaction()
{
    if (active_tx_id_ >= 0) {
        throw std::logic_error("active transaction already open");
    }
    active_tx_id_ = ledger_.beginTx();
}

void TwoPhaseCommitSink::invoke(const LedgerRecord& rec)
{
    if (active_tx_id_ < 0) {
        beginTransaction();
    }
    ledger_.writeTx(active_tx_id_, rec);
}

PreCommittedTx TwoPhaseCommitSink::preCommit(int64_t checkpoint_id)
{
    if (active_tx_id_ < 0) {
        beginTransaction();
    }
    const int64_t tx_id = active_tx_id_;
    ledger_.preCommitTx(tx_id);
    const PreCommittedTx entry{checkpoint_id, tx_id};
    pending_pre_committed_.push_back(entry);
    active_tx_id_ = ledger_.beginTx();
    return entry;
}

std::size_t TwoPhaseCommitSink::notifyCheckpointComplete(int64_t completed_checkpoint_id)
{
    std::size_t committed = 0;
    std::vector<PreCommittedTx> remaining;
    for (const auto& entry : pending_pre_committed_) {
        if (entry.checkpoint_id <= completed_checkpoint_id) {
            ledger_.commitTx(entry.tx_id);
            ++committed;
        } else {
            remaining.push_back(entry);
        }
    }
    pending_pre_committed_.swap(remaining);
    return committed;
}

void TwoPhaseCommitSink::recover(const CompletedCheckpoint& cp)
{
    std::set<int64_t> committed_ids;
    for (const auto& entry : cp.pre_committed_txs) {
        if (entry.checkpoint_id <= cp.checkpoint_id) {
            ledger_.commitTx(entry.tx_id);
            committed_ids.insert(entry.tx_id);
        }
    }

    // Abort every open or uncompleted pre-committed transaction not part of cp.
    for (int64_t tx_id : ledger_.openTxIds()) {
        if (committed_ids.count(tx_id) == 0) {
            ledger_.abortTx(tx_id);
        }
    }

    pending_pre_committed_.clear();
    active_tx_id_ = ledger_.beginTx();
}

const std::vector<PreCommittedTx>& TwoPhaseCommitSink::pendingPreCommitted() const
{
    return pending_pre_committed_;
}

int64_t TwoPhaseCommitSink::activeTxId() const
{
    return active_tx_id_;
}
