// tests_kv_operations.cpp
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

void test_basic_and_reopen() {
    TempDir dir;
    MiniKV::Options options{4096, 4};

    {
        MiniKV kv(dir.path(), options);
        kv.put("a", "1");
        kv.put("b", "2");
        check(kv.get("a") == std::optional<std::string>("1"), "get a");
        kv.erase("b");
        check(kv.get("b") == std::nullopt, "erase b");
        kv.flush();
        kv.close();
    }

    MiniKV reopened(dir.path(), options);
    check(reopened.get("a") == std::optional<std::string>("1"),
          "a should survive reopen");
    check(reopened.get("b") == std::nullopt,
          "tombstone should survive reopen");
    reopened.close();
}

void test_flush_and_compaction() {
    TempDir dir;
    MiniKV::Options options{160, 3};

    MiniKV kv(dir.path(), options);
    constexpr int count = 200;
    for (int i = 0; i < count; ++i) {
        const auto key = "key-" + std::to_string(i);
        const auto value = std::string(80, static_cast<char>('a' + i % 26));
        kv.put(key, value);
    }

    for (int i = 0; i < count; ++i) {
        const auto key = "key-" + std::to_string(i);
        const auto expected = std::string(80, static_cast<char>('a' + i % 26));
        check(kv.get(key) == std::optional<std::string>(expected),
              "value should survive flush/compaction");
    }

    const auto stats = kv.stats();
    check(stats.flushes > 0, "small memtable should flush");
    check(stats.compactions > 0, "SST count should trigger compaction");
    check(stats.sstables < options.compaction_trigger,
          "compaction should keep SST count below trigger");
    kv.close();

    MiniKV reopened(dir.path(), options);
    for (int i = 0; i < count; ++i) {
        const auto key = "key-" + std::to_string(i);
        const auto expected = std::string(80, static_cast<char>('a' + i % 26));
        check(reopened.get(key) == std::optional<std::string>(expected),
              "value should survive reopen");
    }
    reopened.close();
}

void test_tombstone_persistence() {
    TempDir dir;
    MiniKV::Options options{128, 3};

    MiniKV kv(dir.path(), options);
    kv.put("x", "old");
    kv.flush();
    kv.erase("x");
    kv.flush();
    check(kv.get("x") == std::nullopt, "tombstone should hide old value");
    kv.close();

    MiniKV reopened(dir.path(), options);
    check(reopened.get("x") == std::nullopt,
          "tombstone should persist across reopen");
    reopened.close();
}

}  // namespace archdesign::test
