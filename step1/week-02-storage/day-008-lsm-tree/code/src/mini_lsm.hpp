// mini_lsm.hpp
//
// Day 08 的教学实现：一个最小 LSM-tree 存储引擎。
//
// 结构：
//   WAL -> MemTable -> Immutable（本实现同步 flush）-> SSTable
//   get: MemTable -> 新 SST -> 旧 SST（从新到旧）
//   compaction: 合并全部 SST，保留每个 key 的最新版本，丢弃 tombstone
//
// 刻意省略：
//   - skiplist/并发 MemTable；
//   - Manifest / version set / 分层 compaction；
//   - block index、Bloom filter、checksum、压缩；
//   - fsync/原子 rename/崩溃恢复的完整协议（Day 09 深入 WAL）；
//   - 后台 flush/compaction 线程；
//   - MVCC/sequence number/快照读。

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace archdesign {

class MiniLSM {
public:
    struct Options {
        std::size_t memtable_limit = 4096;  // 估算字节数
        std::size_t compaction_trigger = 3; // SST 数量达到后合并
    };

    struct Stats {
        std::uint64_t puts = 0;
        std::uint64_t removes = 0;
        std::uint64_t flushes = 0;
        std::uint64_t compactions = 0;
        std::uint64_t recovered_wal_records = 0;
        std::size_t memtable_bytes = 0;
        std::size_t sstables = 0;
    };

    explicit MiniLSM(std::filesystem::path directory);

    MiniLSM(std::filesystem::path directory, Options options);

    ~MiniLSM();

    MiniLSM(const MiniLSM&) = delete;
    MiniLSM& operator=(const MiniLSM&) = delete;

    void put(const std::string& key, const std::string& value);

    void remove(const std::string& key);

    [[nodiscard]] std::optional<std::string> get(const std::string& key) const;

    // 同步把 memtable 写成 SST，并清空 WAL。生产实现应后台 flush。
    void flush();

    void close();

    [[nodiscard]] Stats stats() const;

private:
    struct Entry {
        std::string key;
        std::string value;
        bool tombstone = false;
    };

    struct SSTable {
        std::uint64_t id = 0;
        std::filesystem::path path;
        std::vector<Entry> entries;
    };

    static constexpr std::uint32_t kSstMagic = 0x31545353u;  // "SST1"
    static constexpr std::uint32_t kMaxField = 0xFFFFFFFFu;

    void ensure_open() const;

    void set_memtable(const std::string& key, std::optional<std::string> value);

    static std::size_t estimate(const std::string& key,
                                const std::optional<std::string>& value);

    void maybe_flush();

    void append_wal(bool tombstone,
                    const std::string& key,
                    const std::string& value);

    void reset_wal();

    void open_wal_append();

    void close_wal();

    std::filesystem::path sst_path(std::uint64_t id) const;

    SSTable write_sst(
        const std::map<std::string, std::optional<std::string>>& entries,
        bool drop_tombstones);

    void write_sst_file(const SSTable& sst) const;

    SSTable load_sst(const std::filesystem::path& path) const;

    void recover();

    void compact();

    std::filesystem::path directory_;
    std::filesystem::path wal_path_;
    Options options_;
    std::map<std::string, std::optional<std::string>> memtable_;
    std::vector<SSTable> sstables_;
    std::ofstream wal_out_;
    std::uint64_t next_sst_id_ = 1;
    std::size_t memtable_bytes_ = 0;
    mutable Stats stats_;
    bool closed_ = false;
};

} // namespace archdesign
