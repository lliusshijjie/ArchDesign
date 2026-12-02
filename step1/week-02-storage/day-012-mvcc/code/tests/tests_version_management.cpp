// tests_version_management.cpp
//
// Day 12 的 MVCC 测试：快照隔离、自己的写、回滚、删除可见性、
// 写冲突和 purge。

#include "test_support.hpp"
#include "mvcc_store.hpp"

#include <optional>

namespace archdesign::test {

using archdesign::MVCCStore;
using archdesign::MVCCWriteConflict;

void test_write_conflict() {
    MVCCStore store;

    const auto t1 = store.begin();
    store.put(t1, "k", "v1");

    const auto t2 = store.begin();
    bool conflict = false;
    try {
        store.put(t2, "k", "v2");
    } catch (const MVCCWriteConflict&) {
        conflict = true;
    }
    check(conflict, "concurrent writers should conflict");

    store.commit(t1);
    store.put(t2, "k", "v2");
    store.commit(t2);

    const auto t3 = store.begin();
    check(store.get(t3, "k") == std::optional<std::string>("v2"),
          "writer after conflict should see its own committed value");
    store.commit(t3);
}

void test_purge_horizon() {
    MVCCStore store;

    const auto t1 = store.begin();
    store.put(t1, "k", "v1");
    store.commit(t1);

    const auto reader = store.begin();

    const auto t2 = store.begin();
    store.put(t2, "k", "v2");
    store.commit(t2);

    check(store.purge() == 0, "purge must not run with an active snapshot");
    check(store.get(reader, "k") == std::optional<std::string>("v1"),
          "reader snapshot should still see v1");

    store.commit(reader);
    const auto removed = store.purge();
    check(removed >= 1, "purge should remove old versions after snapshot ends");
    check(store.version_count("k") == 1, "only latest version should remain");
    check(store.stats().versions == 1, "stats should reflect purge");

    const auto fresh = store.begin();
    check(store.get(fresh, "k") == std::optional<std::string>("v2"),
          "purged store should still return latest value");
    store.commit(fresh);
}

}  // namespace archdesign::test
