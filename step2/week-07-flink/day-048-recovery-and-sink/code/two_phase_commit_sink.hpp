#pragma once

#include "external_ledger.hpp"
#include "recovery_types.hpp"

#include <cstdint>
#include <vector>

class TwoPhaseCommitSink {
public:
    explicit TwoPhaseCommitSink(ExternalLedger& ledger);

    void beginTransaction();
    void invoke(const LedgerRecord& rec);

    // Pre-commit active transaction for checkpoint_id and open a new active transaction.
    PreCommittedTx preCommit(int64_t checkpoint_id);

    // Commit all pre-committed transactions with checkpoint_id <= completed_checkpoint_id.
    std::size_t notifyCheckpointComplete(int64_t completed_checkpoint_id);

    // Recover from a completed checkpoint: commit its pre-committed txs, abort orphaned txs.
    void recover(const CompletedCheckpoint& cp);

    const std::vector<PreCommittedTx>& pendingPreCommitted() const;
    int64_t activeTxId() const;

private:
    ExternalLedger& ledger_;
    int64_t active_tx_id_ = -1;
    std::vector<PreCommittedTx> pending_pre_committed_;
};
