// tests_operations.cpp
//
// Day 08 的最小 LSM 引擎测试：put/get/remove、WAL 恢复、flush、
// compaction 和 tombstone。

#include "test_support.hpp"
#include "mini_lsm.hpp"

#include <filesystem>
#include <optional>
#include <system_error>

namespace archdesign::test {

using archdesign::MiniLSM;

void test_basic_put_get_remove() {
    TempDir dir;
    MiniLSM lsm(dir.path(), MiniLSM::Options{4096, 4});

    lsm.put("a", "1");
    lsm.put("b", "2");
    lsm.put("c", "3");

    check(lsm.get("a") == std::optional<std::string>("1"), "get a");
    check(lsm.get("b") == std::optional<std::string>("2"), "get b");
    check(lsm.get("missing") == std::nullopt, "missing key should be nullopt");

    lsm.remove("b");
    check(lsm.get("b") == std::nullopt, "removed key should be gone");

    lsm.flush();
    check(lsm.get("a") == std::optional<std::string>("1"),
          "get after flush");
    check(lsm.get("b") == std::nullopt, "tombstone after flush");
    lsm.close();

    MiniLSM reopened(dir.path(), MiniLSM::Options{4096, 4});
    check(reopened.get("a") == std::optional<std::string>("1"),
          "get after reopen");
    check(reopened.get("c") == std::optional<std::string>("3"),
          "get c after reopen");
    check(reopened.get("b") == std::nullopt, "tombstone after reopen");
    reopened.close();
}

void test_overwrite_and_tombstone_persistence() {
    TempDir dir;
    MiniLSM::Options options{128, 3};

    MiniLSM lsm(dir.path(), options);
    lsm.put("x", "old");
    lsm.put("x", "new");
    lsm.flush();
    lsm.remove("x");
    lsm.flush();

    check(lsm.get("x") == std::nullopt, "tombstone should hide old value");
    lsm.close();

    MiniLSM reopened(dir.path(), options);
    check(reopened.get("x") == std::nullopt,
          "tombstone should persist across reopen");
    reopened.close();
}

}  // namespace archdesign::test
