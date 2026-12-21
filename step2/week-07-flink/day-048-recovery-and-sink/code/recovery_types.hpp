#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct SourceEvent {
    int64_t offset = 0;
    std::string key;
    int64_t value = 0;
};

struct LedgerRecord {
    int64_t offset = 0;
    std::string key;
    int64_t value = 0;

    bool operator==(const LedgerRecord& other) const
    {
        return offset == other.offset && key == other.key && value == other.value;
    }
};

enum class SinkTxState {
    Open,
    PreCommitted,
    Committed,
    Aborted
};

struct PreCommittedTx {
    int64_t checkpoint_id = 0;
    int64_t tx_id = 0;
};

struct CompletedCheckpoint {
    int64_t checkpoint_id = 0;
    std::size_t source_offset = 0;
    std::map<std::string, int64_t> operator_state;
    std::vector<PreCommittedTx> pre_committed_txs;
    bool notify_delivered = false;
};
