// tests_visibility.cpp
//
// Day 12 的 MVCC 测试：快照隔离、自己的写、回滚、删除可见性、
// 写冲突和 purge。

#include "test_support.hpp"
#include "mvcc_store.hpp"

#include <optional>

namespace archdesign::test {

using archdesign::MVCCStore;

void test_snapshot_isolation() {
    MVCCStore store;

    const auto t1 = store.begin();
    store.put(t1, "k", "v1");
    store.commit(t1);

    const auto reader = store.begin();

    const auto writer = store.begin();
    store.put(writer, "k", "v2");
    store.commit(writer);

    check(store.get(reader, "k") == std::optional<std::string>("v1"),
          "reader should keep its old snapshot");
    check(store.version_count("k") == 2, "two versions should exist");

    const auto fresh = store.begin();
    check(store.get(fresh, "k") == std::optional<std::string>("v2"),
          "new transaction should see the new version");

    store.commit(reader);
    store.commit(fresh);
}

void test_own_write_and_rollback() {
    MVCCStore store;

    const auto t1 = store.begin();
    store.put(t1, "a", "1");
    check(store.get(t1, "a") == std::optional<std::string>("1"),
          "own write should be visible");
    store.put(t1, "a", "2");
    check(store.get(t1, "a") == std::optional<std::string>("2"),
          "own latest write should be visible");
    store.erase(t1, "a");
    check(store.get(t1, "a") == std::nullopt,
          "own delete should hide the value");
    store.abort(t1);

    const auto t2 = store.begin();
    check(store.get(t2, "a") == std::nullopt,
          "aborted insert should not create a visible key");
    store.commit(t2);
}

void test_aborted_update_restores_old_value() {
    MVCCStore store;

    const auto t1 = store.begin();
    store.put(t1, "k", "old");
    store.commit(t1);

    const auto t2 = store.begin();
    store.put(t2, "k", "new");
    store.abort(t2);

    const auto t3 = store.begin();
    check(store.get(t3, "k") == std::optional<std::string>("old"),
          "aborted update should restore the old version");
    store.commit(t3);
}

void test_delete_visibility() {
    MVCCStore store;

    const auto t1 = store.begin();
    store.put(t1, "k", "v1");
    store.commit(t1);

    const auto reader = store.begin();

    const auto deleter = store.begin();
    store.erase(deleter, "k");
    store.commit(deleter);

    check(store.get(reader, "k") == std::optional<std::string>("v1"),
          "reader should not see a delete committed after its snapshot");

    const auto fresh = store.begin();
    check(store.get(fresh, "k") == std::nullopt,
          "new transaction should see the delete");

    store.commit(reader);
    store.commit(fresh);

    check(store.version_count("k") == 2, "value + tombstone");
    const auto removed = store.purge();
    check(removed >= 1, "purge should remove dead versions");
    check(store.version_count("k") == 0, "purged tombstone should remove key");
}

}  // namespace archdesign::test
