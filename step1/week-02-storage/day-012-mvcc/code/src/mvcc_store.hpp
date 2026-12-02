// mvcc_store.hpp
//
// Day 12 的教学实现：一个最小 MVCC 键值存储。
//
// 直觉：
//   每次写入不是覆盖旧值，而是追加一个“版本”；
//   每个事务开始时保存一个快照（哪些事务还没结束）；
//   读取时从新到旧找“对这个快照可见”的第一个版本。
//
// 版本字段：
//   xmin  = 创建这个版本的事务
//   xmax  = 删除/更新这个版本的事务（0 表示还没被删）
//   value / tombstone
//
// 可见性规则（简化 PostgreSQL 风格）：
//   创建者：自己的写可见；已提交、且在快照之前、且不在快照活跃集合中，才可见。
//   删除者：自己的删除可见；已提交、且在快照之前、且不在活跃集合中，才算删掉。
//
// 异常约定：一次调用失败时保留已有状态；部分登记先撤销再原样抛出。
// 写冲突/非法事务交给调用者处理，不把异常伪装成“读取不存在”。
//
// 省略：
//   - 真正的 undo/rollback 链、WAL/redo；
//   - 可串行化冲突检测、间隙锁；
//   - 索引可见性、范围扫描；
//   - 长事务 horizon、增量 purge、VACUUM；
//   - 多线程 latch。

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace archdesign {

using TxId = std::uint64_t;

class MVCCWriteConflict : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class MVCCStore {
public:
    struct Snapshot {
        TxId xmax = 0;  // 快照开始时下一个事务 id
        std::unordered_set<TxId> active;
    };

    struct Version {
        TxId xmin = 0;
        TxId xmax = 0;
        std::string value;
        bool tombstone = false;
    };

    // vector 扩容、erase/purge 搬移版本时不能在移动途中抛异常。
    static_assert(std::is_nothrow_move_constructible_v<Version> &&
                  std::is_nothrow_move_assignable_v<Version>,
                  "Version must be nothrow movable");

    struct Stats {
        std::size_t keys = 0;
        std::size_t versions = 0;
        std::size_t active_transactions = 0;
    };

    TxId begin();

    void commit(TxId txid);

    void abort(TxId txid);

    void put(TxId txid, const std::string& key, std::string value);

    void erase(TxId txid, const std::string& key);

    [[nodiscard]] std::optional<std::string> get(TxId txid,
                                                 const std::string& key) const;

    // 没有活跃事务时，做一次保守清理：只保留每个 key 最新的已提交版本。
    // 若最新版本是 tombstone，则整个 key 可以删掉。
    std::size_t purge();

    [[nodiscard]] std::size_t version_count(const std::string& key) const;

    [[nodiscard]] Stats stats() const;

private:
    enum class Status { Active, Committed, Aborted };

    struct Transaction {
        TxId id = 0;
        Snapshot snapshot;
        Status status = Status::Active;
    };

    void append_version(const Transaction& tx,
                        const std::string& key,
                        std::string value,
                        bool tombstone);

    [[nodiscard]] Transaction& find_active(TxId txid);

    [[nodiscard]] Status status_of(TxId txid) const;

    [[nodiscard]] bool visible(const Version& version,
                               const Transaction& tx) const;

    void check_write_conflict(const std::vector<Version>& versions,
                              TxId txid,
                              const Transaction& tx) const;

    TxId next_txid_ = 1;
    std::unordered_map<TxId, Transaction> transactions_;
    std::unordered_set<TxId> active_;
    std::map<std::string, std::vector<Version>> data_;
};

} // namespace archdesign
