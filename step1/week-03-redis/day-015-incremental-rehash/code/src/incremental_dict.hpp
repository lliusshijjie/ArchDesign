// incremental_dict.hpp
//
// Day 15 的最小实现：Redis dict.c 的“双表 + rehashidx + 每次操作搬一个桶”。
//
// 只保留教学需要的骨架：
//   * 链地址法（每桶一条链），表大小始终是 2 的幂；
//   * 扩容/缩容都走同一套渐进式迁移；
//   * 每次 lookup / insert / delete 顺手搬一格；
//   * 暂停 rehash（对应 Redis 的 dictPauseRehashing）；
//   * 反序二进制游标 SCAN（对应 dictScan）。
//
// 和 Redis 的差异（故意保留，便于把注意力放在迁移逻辑上）：
//   * 用 std::list 表示桶，splice 就是“整条链搬走”，不用手写指针重连；
//   * 哈希函数用 FNV-1a（确定、无密钥），Redis 用带随机种子的 SipHash；
//   * 没有 fork/COW、maxmemory、active-defrag 这些策略层，只保留机制。
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <string>
#include <string_view>
#include <vector>

namespace archdesign {

class IncrementalDict;

// RAII 守卫：暂停期间不搬桶。
// 对应 Redis 的 dictPauseRehashing()/dictResumeRehashing()，用计数器支持嵌套。
class RehashPause {
public:
    explicit RehashPause(IncrementalDict& dict);
    ~RehashPause();

    RehashPause(const RehashPause&) = delete;
    RehashPause& operator=(const RehashPause&) = delete;

private:
    IncrementalDict& dict_;
};

class IncrementalDict {
public:
    // Redis: DICT_HT_INITIAL_SIZE / DICT_HT_INITIAL_EXP = 4 / 2。
    static constexpr std::size_t kMinSlots = 4;
    // Redis: dictRehash() 里 “n*10” 的空桶上限。
    static constexpr std::size_t kEmptyVisitFactor = 10;

    struct Entry {
        std::string key;
        std::string value;
    };

    // 观测指标：真实系统里这些值应该进 INFO / metrics，而不是只给测试用。
    struct Stats {
        std::size_t slots[2] = {0, 0};      // 两张表的桶数
        std::size_t used[2] = {0, 0};       // 两张表各自装了多少条目
        std::int64_t rehash_index = -1;     // -1 表示没在搬；否则是旧表下一个待搬的桶
        std::size_t buckets_moved = 0;      // 累计搬走的桶数
        std::size_t entries_moved = 0;      // 累计搬走的条目数
        std::size_t steps = 0;              // 实际执行的 rehash 步数
        std::size_t max_buckets_per_step = 0;
        std::size_t empty_buckets_skipped = 0;
        std::size_t step_time_ns = 0;       // 所有步的总耗时
        std::size_t max_step_time_ns = 0;
    };

    explicit IncrementalDict(std::size_t initial_slots = 0);

    // 插入（key 已存在返回 false，和 Redis dictAdd 语义一致）。
    bool insert(std::string key, std::string value);
    // 删除；key 不存在返回 false。
    bool erase(std::string_view key);
    // 查找。注意：不是 const 的——一次查找也会推进 rehash。
    Entry* find(std::string_view key);

    std::size_t size() const { return tables_[0].used + tables_[1].used; }
    std::size_t slots(int table) const;
    std::size_t used(int table) const;
    bool rehashing() const { return rehash_index_ >= 0; }
    std::int64_t rehash_index() const { return rehash_index_; }

    // 手工扩容/缩容。min_slots 会向上取整到 2 的幂；已在 rehash 中则返回 false。
    bool expand(std::size_t min_slots);
    // 负载因子低于 10% 时缩容（对应 server.c 的 htNeedsResize + dictResize）。
    bool shrink();
    bool needs_shrink() const;

    // 搬最多 buckets 个非空桶；返回是否仍在 rehash。
    bool rehash_buckets(std::size_t buckets);
    // 按时间预算搬（对应 dictRehashMilliseconds，serverCron 每轮给 1ms）。
    std::size_t rehash_milliseconds(int milliseconds);
    // 一次性搬完：只用来对照“停世界”版本的最大停顿。
    void full_rehash_now();

    void pause_rehashing() { ++pause_depth_; }
    void resume_rehashing();

    // SCAN。无状态游标：cursor 从 0 开始，返回 0 表示结束。
    // 保证：遍历全程都在的 key 至少被访问一次；rehash 期间可能重复。
    std::uint64_t scan(std::uint64_t cursor, const std::function<void(const Entry&)>& visit);

    Stats stats() const;
    std::size_t longest_chain() const;
    // 走一遍两张表数条目：用来验证 used 计数没有漂移。
    std::size_t count_entries() const;
    // 调试用：返回某张表每个桶里的 key。
    std::vector<std::vector<std::string>> bucket_keys(int table) const;

    // 上一步搬了哪个桶 / 搬走几个条目（-1 表示这一步没搬桶），供 trace 用。
    std::int64_t last_moved_bucket() const { return last_moved_bucket_; }
    std::size_t last_moved_entries() const { return last_moved_entries_; }

private:
    using TimePoint = std::chrono::steady_clock::time_point;

    struct Table {
        std::vector<std::list<Entry>> buckets;
        std::size_t used = 0;
    };

    static std::uint64_t hash(std::string_view key);
    static std::uint64_t reverse_bits(std::uint64_t value);
    static std::size_t next_pow2(std::size_t slots);

    std::uint64_t mask(int table) const;
    void step();
    void finish_rehash();
    void record_step(TimePoint start, std::size_t moved_buckets);

    // 新表里的落点：
    //   扩容：必须重算 hash（多出来的高位决定了落在 0/1 两份的哪一份）；
    //   缩容：旧桶号就是 hash & mask_old，新掩码是它的子集，直接掩码即可。
    std::size_t destination_index(std::string_view key, std::size_t old_index) const;
    bool table_contains(int table, std::size_t index, std::string_view key) const;
    void push_front(int table, std::size_t index, std::string key, std::string value);
    void emit_bucket(int table, std::uint64_t index,
                     const std::function<void(const Entry&)>& visit) const;

    Table tables_[2];
    std::int64_t rehash_index_ = -1;
    int pause_depth_ = 0;

    std::int64_t last_moved_bucket_ = -1;
    std::size_t last_moved_entries_ = 0;

    std::size_t buckets_moved_ = 0;
    std::size_t entries_moved_ = 0;
    std::size_t steps_ = 0;
    std::size_t max_buckets_per_step_ = 0;
    std::size_t empty_buckets_skipped_ = 0;
    std::size_t step_time_ns_ = 0;
    std::size_t max_step_time_ns_ = 0;
};

}  // namespace archdesign
