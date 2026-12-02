#include "mvcc_store.hpp"

#include <utility>

namespace archdesign {

void MVCCStore::put(TxId txid, const std::string& key, std::string value) {
    auto& tx = find_active(txid);
    append_version(tx, key, std::move(value), false);
}

void MVCCStore::erase(TxId txid, const std::string& key) {
    auto& tx = find_active(txid);
    append_version(tx, key, "", true);
}

std::optional<std::string> MVCCStore::get(TxId txid,
                                          const std::string& key) const {
    const auto tx_it = transactions_.find(txid);
    if (tx_it == transactions_.end() ||
        tx_it->second.status != Status::Active) {
        throw std::logic_error("get from inactive transaction");
    }
    const Transaction& tx = tx_it->second;

    const auto data_it = data_.find(key);
    if (data_it == data_.end()) {
        return std::nullopt;
    }

    const auto& versions = data_it->second;
    for (auto it = versions.rbegin(); it != versions.rend(); ++it) {
        if (visible(*it, tx)) {
            if (it->tombstone) {
                return std::nullopt;
            }
            return it->value;
        }
    }
    return std::nullopt;
}

std::size_t MVCCStore::version_count(const std::string& key) const {
    const auto it = data_.find(key);
    return it == data_.end() ? 0 : it->second.size();
}

MVCCStore::Stats MVCCStore::stats() const {
    Stats result;
    result.keys = data_.size();
    result.active_transactions = active_.size();
    for (const auto& [key, versions] : data_) {
        (void)key;
        result.versions += versions.size();
    }
    return result;
}

void MVCCStore::append_version(const Transaction& tx,
                               const std::string& key,
                               std::string value,
                               bool tombstone) {
    const auto data_it = data_.find(key);
    Version next{tx.id, 0, std::move(value), tombstone};
    if (data_it == data_.end()) {
        // 先在局部容器准备完整版本链。分配失败时不留下空 key。
        std::vector<Version> prepared;
        prepared.push_back(std::move(next));
        data_.emplace(key, std::move(prepared));
        return;
    }

    auto& versions = data_it->second;
    check_write_conflict(versions, tx.id, tx);
    const auto old_size = versions.size();
    bool invalidate_previous = false;
    if (old_size != 0) {
        const auto& latest = versions.back();
        invalidate_previous = latest.xmax == 0 || latest.xmax == tx.id ||
                              status_of(latest.xmax) == Status::Aborted;
    }

    // 可能失败的追加先执行，成功后才标记旧版本。push_back 可能扩容，
    // 因此后面使用下标重新定位，不能继续使用旧引用。
    versions.push_back(std::move(next));
    if (invalidate_previous) {
        versions[old_size - 1].xmax = tx.id;
    }
}

bool MVCCStore::visible(const Version& version,
                        const Transaction& tx) const {
    const TxId self = tx.id;
    const auto& snapshot = tx.snapshot;

    bool creator_visible = false;
    if (version.xmin == self) {
        creator_visible = true;
    } else if (status_of(version.xmin) == Status::Committed &&
               version.xmin < snapshot.xmax &&
               snapshot.active.find(version.xmin) ==
                   snapshot.active.end()) {
        creator_visible = true;
    }
    if (!creator_visible) {
        return false;
    }

    if (version.xmax == 0) {
        return true;
    }
    if (version.xmax == self) {
        return false;
    }
    if (status_of(version.xmax) != Status::Committed) {
        return true;  // 删除者回滚/未提交，旧版本仍然可见
    }
    if (version.xmax >= snapshot.xmax ||
        snapshot.active.find(version.xmax) != snapshot.active.end()) {
        return true;  // 删除发生在快照之后，不影响本快照
    }
    return false;
}

void MVCCStore::check_write_conflict(const std::vector<Version>& versions,
                                     TxId txid,
                                     const Transaction& tx) const {
    (void)tx;
    if (versions.empty()) {
        return;
    }
    const Version& latest = versions.back();
    if (latest.xmin != txid &&
        status_of(latest.xmin) == Status::Active) {
        throw MVCCWriteConflict("another transaction is writing this key");
    }
    if (latest.xmax != 0 && latest.xmax != txid &&
        status_of(latest.xmax) == Status::Active) {
        throw MVCCWriteConflict("another transaction is deleting this key");
    }
}

}  // namespace archdesign
