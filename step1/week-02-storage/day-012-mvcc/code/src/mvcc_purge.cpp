#include "mvcc_store.hpp"

#include <algorithm>

namespace archdesign {

std::size_t MVCCStore::purge() {
    if (!active_.empty()) {
        return 0;  // 有活跃快照，保守不清理
    }

    // status_of 可能报告无效的事务引用：先完成检查，避免 remove_if
    // 已搬移部分版本后才抛异常。当前实现为单线程，清理期间状态不变。
    for (const auto& item : data_) {
        for (const auto& version : item.second) {
            (void)status_of(version.xmin);
        }
    }

    std::size_t removed = 0;
    for (auto it = data_.begin(); it != data_.end();) {
        auto& versions = it->second;
        const auto previous_count = versions.size();

        // 先移除创建者已回滚的版本。
        versions.erase(
            std::remove_if(versions.begin(), versions.end(),
                           [&](const Version& version) {
                               return status_of(version.xmin) ==
                                      Status::Aborted;
                           }),
            versions.end());

        if (versions.empty() || versions.back().tombstone) {
            removed += previous_count;
            it = data_.erase(it);
            continue;
        }

        removed += previous_count - 1; // 包含本轮先移除的 Aborted 版本。
        versions.erase(versions.begin(), versions.end() - 1);
        ++it;
    }
    return removed;
}

}  // namespace archdesign
