#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace archdesign {

namespace fs = std::filesystem;

using MemTable = std::map<std::string, std::optional<std::string>>;

struct RecoveryReport {
    std::uint64_t records = 0;
    std::uint64_t truncated_bytes = 0;
};

// ---------------------------------------------------------------- WAL

class Wal {
public:
    explicit Wal(fs::path path);

    Wal(const Wal&) = delete;
    Wal& operator=(const Wal&) = delete;

    ~Wal();

    // 读取 WAL，把记录应用到 memtable；损坏/不完整的尾部会被截断。
    RecoveryReport recover(MemTable& memtable);

    void open_append();

    void append(bool tombstone, std::string_view key, std::string_view value);

    void reset();

    void close();

private:
    static std::uint32_t fnv1a(bool tombstone, std::string_view key,
                               std::string_view value);

    fs::path path_;
    std::ofstream out_;
};

// ---------------------------------------------------------------- SSTable

}  // namespace archdesign
