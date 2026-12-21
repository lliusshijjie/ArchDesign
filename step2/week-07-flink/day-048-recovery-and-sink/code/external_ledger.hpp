#pragma once

#include "recovery_types.hpp"

#include <cstdint>
#include <map>
#include <vector>

class ExternalLedger {
public:
    void appendDirect(const LedgerRecord& rec);

    int64_t beginTx();
    void writeTx(int64_t tx_id, const LedgerRecord& rec);
    void preCommitTx(int64_t tx_id);
    // Idempotent: committing an already committed transaction is a safe no-op.
    void commitTx(int64_t tx_id);
    void abortTx(int64_t tx_id);

    SinkTxState txState(int64_t tx_id) const;
    std::vector<int64_t> openTxIds() const;
    const std::vector<LedgerRecord>& committedRecords() const;

private:
    struct TxData {
        SinkTxState state = SinkTxState::Open;
        std::vector<LedgerRecord> staged;
    };

    int64_t next_tx_id_ = 1;
    std::map<int64_t, TxData> txs_;
    std::vector<LedgerRecord> committed_records_;
};
