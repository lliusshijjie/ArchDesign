#include "transactional_sink_store.hpp"

#include <stdexcept>

TransactionalSinkStore::TransactionalSinkStore()
{
    active_tx_id_ = next_tx_id_++;
    txs_[active_tx_id_] = TxEntry{TxState::Open, {}};
}

void TransactionalSinkStore::write(const WindowOutput& out)
{
    txs_.at(active_tx_id_).staged.push_back(out);
}

int64_t TransactionalSinkStore::preCommit()
{
    const int64_t tx_id = active_tx_id_;
    auto& entry = txs_.at(tx_id);
    if (entry.state != TxState::Open) {
        throw std::logic_error("active tx is not open");
    }
    entry.state = TxState::PreCommitted;
    active_tx_id_ = next_tx_id_++;
    txs_[active_tx_id_] = TxEntry{TxState::Open, {}};
    return tx_id;
}

void TransactionalSinkStore::commit(int64_t tx_id)
{
    if (tx_id < 0) {
        return;
    }
    auto it = txs_.find(tx_id);
    if (it == txs_.end()) {
        throw std::out_of_range("unknown tx id");
    }
    if (it->second.state == TxState::Committed) {
        return;  // Idempotent commit on recovery.
    }
    if (it->second.state != TxState::PreCommitted) {
        throw std::logic_error("tx must be PreCommitted before commit");
    }
    for (const auto& out : it->second.staged) {
        committed_outputs_.push_back(out);
    }
    it->second.staged.clear();
    it->second.state = TxState::Committed;
}

void TransactionalSinkStore::recover(int64_t committed_tx_id)
{
    if (committed_tx_id >= 0) {
        commit(committed_tx_id);
    }
    for (auto& [id, entry] : txs_) {
        if (entry.state == TxState::Open || entry.state == TxState::PreCommitted) {
            entry.staged.clear();
            entry.state = TxState::Aborted;
            ++aborted_tx_count_;
        }
    }
    active_tx_id_ = next_tx_id_++;
    txs_[active_tx_id_] = TxEntry{TxState::Open, {}};
}

const std::vector<WindowOutput>& TransactionalSinkStore::committedOutputs() const
{
    return committed_outputs_;
}

std::size_t TransactionalSinkStore::abortedTxCount() const
{
    return aborted_tx_count_;
}

int64_t TransactionalSinkStore::activeTxId() const
{
    return active_tx_id_;
}
