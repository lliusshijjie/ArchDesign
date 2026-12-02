// tests_wal_recovery.cpp
//
// Day 14 周复盘测试：把 WAL / MemTable / SST / compaction 组装起来，
// 验证正常读写、崩溃恢复、部分尾记录截断、校验和、compaction 和 tombstone。

#include "test_support.hpp"
#include "mini_kv.hpp"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace archdesign::test {

using archdesign::MiniKV;

void test_wal_recovery_without_flush() {
    TempDir dir;
    MiniKV::Options options{4096, 4};

    {
        MiniKV kv(dir.path(), options);
        kv.put("alpha", "one");
        kv.put("beta", "two");
        // 故意不 close：析构只关闭 WAL，不 flush memtable。
    }

    MiniKV recovered(dir.path(), options);
    check(recovered.get("alpha") == std::optional<std::string>("one"),
          "WAL should recover alpha");
    check(recovered.get("beta") == std::optional<std::string>("two"),
          "WAL should recover beta");
    check(recovered.stats().recovered_wal_records >= 2,
          "WAL replay should count records");
    recovered.close();
}

void test_partial_tail_is_truncated() {
    TempDir dir;
    MiniKV::Options options{4096, 4};

    {
        MiniKV kv(dir.path(), options);
        kv.put("a", "1");
    }

    {
        std::ofstream wal(dir.path() / "wal.log",
                          std::ios::binary | std::ios::app);
        wal << "bad-tail";
    }

    MiniKV with_tail(dir.path(), options);
    check(with_tail.stats().truncated_wal_bytes == 8,
          "partial tail should be truncated");
    check(with_tail.get("a") == std::optional<std::string>("1"),
          "valid prefix should be recovered");
    with_tail.put("b", "2");
    with_tail.close();

    MiniKV reopened(dir.path(), options);
    check(reopened.get("a") == std::optional<std::string>("1"),
          "a after tail recovery");
    check(reopened.get("b") == std::optional<std::string>("2"),
          "append after truncation should work");
    reopened.close();
}

void test_checksum_corruption_truncates_tail() {
    TempDir dir;
    MiniKV::Options options{4096, 4};

    {
        MiniKV kv(dir.path(), options);
        kv.put("a", "1");
        kv.put("b", "2");
    }

    {
        std::fstream wal(dir.path() / "wal.log",
                         std::ios::binary | std::ios::in | std::ios::out);
        wal.seekp(-1, std::ios::end);
        char byte = 0;
        wal.seekg(-1, std::ios::end);
        wal.read(&byte, 1);
        byte = static_cast<char>(byte ^ 0x5A);
        wal.clear();
        wal.seekp(-1, std::ios::end);
        wal.write(&byte, 1);
    }

    MiniKV recovered(dir.path(), options);
    check(recovered.stats().truncated_wal_bytes > 0,
          "bad checksum should truncate the record tail");
    check(recovered.get("a") == std::optional<std::string>("1"),
          "record before corruption should survive");
    check(recovered.get("b") == std::nullopt,
          "corrupted record should not be applied");
    recovered.close();
}

}  // namespace archdesign::test
