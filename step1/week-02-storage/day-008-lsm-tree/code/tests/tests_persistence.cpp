// tests_persistence.cpp
//
// Day 08 的最小 LSM 引擎测试：put/get/remove、WAL 恢复、flush、
// compaction 和 tombstone。

#include "test_support.hpp"
#include "mini_lsm.hpp"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace archdesign::test {

using archdesign::MiniLSM;

void test_wal_recovery() {
    TempDir dir;

    {
        MiniLSM lsm(dir.path(), MiniLSM::Options{4096, 4});
        lsm.put("alpha", "one");
        lsm.put("beta", "two");
        lsm.remove("alpha");
        // 故意不调用 close()：析构只关闭 WAL，不把 memtable 写成 SST。
    }

    MiniLSM recovered(dir.path(), MiniLSM::Options{4096, 4});
    check(recovered.get("alpha") == std::nullopt,
          "WAL should recover tombstone");
    check(recovered.get("beta") == std::optional<std::string>("two"),
          "WAL should recover value");
    check(recovered.stats().recovered_wal_records >= 3,
          "WAL replay should count records");
    recovered.close();
}

void test_flush_and_compaction() {
    TempDir dir;
    MiniLSM::Options options;
    options.memtable_limit = 160;
    options.compaction_trigger = 3;

    MiniLSM lsm(dir.path(), options);
    constexpr int count = 200;

    for (int i = 0; i < count; ++i) {
        const auto key = "key-" + std::to_string(i);
        const auto value = std::string(80, static_cast<char>('a' + i % 26));
        lsm.put(key, value);
    }

    for (int i = 0; i < count; ++i) {
        const auto key = "key-" + std::to_string(i);
        const auto expected = std::string(80, static_cast<char>('a' + i % 26));
        const auto value = lsm.get(key);
        check(value.has_value() && *value == expected,
              "value should survive flush/compaction");
    }

    const auto stats = lsm.stats();
    check(stats.flushes > 0, "small memtable should trigger flushes");
    check(stats.compactions > 0, "SST count should trigger compaction");
    check(stats.sstables < options.compaction_trigger,
          "compaction should keep SST count below the trigger");

    lsm.close();

    MiniLSM reopened(dir.path(), options);
    for (int i = 0; i < count; ++i) {
        const auto key = "key-" + std::to_string(i);
        const auto expected = std::string(80, static_cast<char>('a' + i % 26));
        const auto value = reopened.get(key);
        check(value.has_value() && *value == expected,
              "value should survive reopen after compaction");
    }
    reopened.close();
}

}  // namespace archdesign::test
