#pragma once

#include "lab_types.hpp"

#include <cstdint>
#include <map>
#include <vector>

class TransactionalSinkStore {
public:
    TransactionalSinkStore();

    void write(const WindowOutput& out);
    int64_t preCommit();
    void commit(int64_t tx_id);
    void recover(int64_t committed_tx_id);

    const std::vector<WindowOutput>& committedOutputs() const;
    std::size_t abortedTxCount() const;
    int64_t activeTxId() const;

private:
    enum class TxState { Open, PreCommitted, Committed, Aborted };

    struct TxEntry {
        TxState state = TxState::Open;
        std::vector<WindowOutput> staged;
    };

    int64_t next_tx_id_ = 1;
    int64_t active_tx_id_ = -1;
    std::size_t aborted_tx_count_ = 0;
    std::map<int64_t, TxEntry> txs_;
    std::vector<WindowOutput> committed_outputs_;
};
