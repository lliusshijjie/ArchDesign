#include "external_ledger.hpp"

#include <stdexcept>

void ExternalLedger::appendDirect(const LedgerRecord& rec)
{
    committed_records_.push_back(rec);
}

int64_t ExternalLedger::beginTx()
{
    const int64_t tx_id = next_tx_id_++;
    txs_[tx_id] = TxData{SinkTxState::Open, {}};
    return tx_id;
}

void ExternalLedger::writeTx(int64_t tx_id, const LedgerRecord& rec)
{
    auto it = txs_.find(tx_id);
    if (it == txs_.end() || it->second.state != SinkTxState::Open) {
        throw std::logic_error("cannot write to non-open tx: " + std::to_string(tx_id));
    }
    it->second.staged.push_back(rec);
}

void ExternalLedger::preCommitTx(int64_t tx_id)
{
    auto it = txs_.find(tx_id);
    if (it == txs_.end() || it->second.state != SinkTxState::Open) {
        throw std::logic_error("cannot pre-commit tx: " + std::to_string(tx_id));
    }
    it->second.state = SinkTxState::PreCommitted;
}

void ExternalLedger::commitTx(int64_t tx_id)
{
    auto it = txs_.find(tx_id);
    if (it == txs_.end()) {
        throw std::out_of_range("unknown tx: " + std::to_string(tx_id));
    }
    if (it->second.state == SinkTxState::Committed) {
        return;  // Idempotent commit on recovery.
    }
    if (it->second.state != SinkTxState::PreCommitted) {
        throw std::logic_error("cannot commit tx not in PreCommitted state: " + std::to_string(tx_id));
    }
    for (const auto& rec : it->second.staged) {
        committed_records_.push_back(rec);
    }
    it->second.staged.clear();
    it->second.state = SinkTxState::Committed;
}

void ExternalLedger::abortTx(int64_t tx_id)
{
    auto it = txs_.find(tx_id);
    if (it == txs_.end()) {
        return;
    }
    if (it->second.state == SinkTxState::Committed) {
        throw std::logic_error("cannot abort an already committed tx");
    }
    it->second.staged.clear();
    it->second.state = SinkTxState::Aborted;
}

SinkTxState ExternalLedger::txState(int64_t tx_id) const
{
    return txs_.at(tx_id).state;
}

std::vector<int64_t> ExternalLedger::openTxIds() const
{
    std::vector<int64_t> ids;
    for (const auto& [id, data] : txs_) {
        if (data.state == SinkTxState::Open || data.state == SinkTxState::PreCommitted) {
            ids.push_back(id);
        }
    }
    return ids;
}

const std::vector<LedgerRecord>& ExternalLedger::committedRecords() const
{
    return committed_records_;
}
