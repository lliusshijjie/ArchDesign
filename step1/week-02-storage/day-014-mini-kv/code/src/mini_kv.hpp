// mini_kv.hpp
//
// Day 14 周复盘：把 W2 的组件拼成一个可运行的 Mini KV Engine。
//
// 组件边界：
//   WAL        —— 追加写 + 恢复 + 部分尾记录截断
//   MemTable   —— 内存有序表 + tombstone
//   SSTable    —— 不可变有序文件
//   Compaction —— 全量合并，保留最新版本
//   MiniKV     —— 组合以上组件，暴露 put/get/erase/flush/close
//
// 这是“复盘 + 集成”，不是生产引擎：
//   - 单线程；
//   - 没有 Manifest/VersionSet；
//   - 没有分层 compaction；
//   - 没有 fsync/原子 rename；
//   - 没有 block index/Bloom filter；
//   - 没有 MVCC/事务。

#pragma once

#include "wal.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace archdesign {

struct KVEntry {
    std::string key;
    std::string value;
    bool tombstone = false;
};

struct SSTable {
    std::uint64_t id = 0;
    fs::path path;
    std::vector<KVEntry> entries;
};

// ---------------------------------------------------------------- MiniKV

class MiniKV {
public:
    struct Options {
        std::size_t memtable_limit = 4096;
        std::size_t compaction_trigger = 3;
    };

    struct Stats {
        std::uint64_t puts = 0;
        std::uint64_t removes = 0;
        std::uint64_t flushes = 0;
        std::uint64_t compactions = 0;
        std::uint64_t recovered_wal_records = 0;
        std::uint64_t truncated_wal_bytes = 0;
        std::size_t memtable_bytes = 0;
        std::size_t sstables = 0;
    };

    explicit MiniKV(fs::path directory);

    MiniKV(fs::path directory, Options options);

    ~MiniKV();

    MiniKV(const MiniKV&) = delete;
    MiniKV& operator=(const MiniKV&) = delete;

    void put(const std::string& key, const std::string& value);

    void erase(const std::string& key);

    [[nodiscard]] std::optional<std::string> get(const std::string& key) const;

    void flush();

    void close();

    [[nodiscard]] Stats stats() const;

private:
    static constexpr std::uint32_t kSstMagic = 0x3153564bu;  // "KVS1"

    void ensure_open() const;

    static std::size_t estimate(const std::string& key,
                                const std::optional<std::string>& value);

    void set_memtable(const std::string& key, std::optional<std::string> value);

    void rebuild_memtable_bytes();

    void maybe_flush();

    fs::path sst_path(std::uint64_t id) const;

    SSTable write_sst(const MemTable& memtable);

    SSTable load_sst(const fs::path& path) const;

    void load_sstables();

    void compact();

    fs::path directory_;
    Wal wal_;
    Options options_;
    MemTable memtable_;
    std::vector<SSTable> sstables_;
    std::size_t memtable_bytes_ = 0;
    std::uint64_t next_sst_id_ = 1;
    mutable Stats stats_;
    bool closed_ = false;
};

} // namespace archdesign
