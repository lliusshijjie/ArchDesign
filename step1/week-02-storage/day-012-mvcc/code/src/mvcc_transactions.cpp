#include "mvcc_store.hpp"

#include <utility>

namespace archdesign {

TxId MVCCStore::begin() {
    if (next_txid_ == 0) {
        throw std::overflow_error("transaction ids exhausted");
    }
    const TxId id = next_txid_;
    Snapshot snapshot;
    snapshot.xmax = id;
    snapshot.active = active_;

    const auto [it, inserted] = transactions_.emplace(
        id, Transaction{id, std::move(snapshot), Status::Active});
    if (!inserted) {
        throw std::logic_error("duplicate transaction id");
    }
    try {
        if (!active_.insert(id).second) {
            throw std::logic_error("transaction is already active");
        }
    } catch (...) {
        // 第二张表登记失败，撤销第一张表；保留原异常交给调用者。
        transactions_.erase(it);
        throw;
    }
    ++next_txid_; // 两处登记都成功才消耗编号；溢出到 0 后拒绝后续 begin。
    return id;
}

void MVCCStore::commit(TxId txid) {
    auto& tx = find_active(txid);
    tx.status = Status::Committed;
    active_.erase(txid);
}

void MVCCStore::abort(TxId txid) {
    auto& tx = find_active(txid);
    tx.status = Status::Aborted;
    active_.erase(txid);
}

MVCCStore::Transaction& MVCCStore::find_active(TxId txid) {
    const auto it = transactions_.find(txid);
    if (it == transactions_.end() || it->second.status != Status::Active) {
        throw std::logic_error("transaction is not active");
    }
    return it->second;
}

MVCCStore::Status MVCCStore::status_of(TxId txid) const {
    if (txid == 0) {
        return Status::Committed;
    }
    const auto it = transactions_.find(txid);
    if (it == transactions_.end()) {
        throw std::logic_error("unknown transaction id");
    }
    return it->second.status;
}

}  // namespace archdesign
