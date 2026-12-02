// tests_lru.cpp
//
// Day 10 的 Buffer Pool 测试：命中、淘汰、pin、young/old、脏页回写。

#include "test_support.hpp"
#include "buffer_pool.hpp"

#include <cstddef>

namespace archdesign::test {

using archdesign::BufferPool;
using archdesign::MemoryPageStore;
using archdesign::PageId;

void test_hit_promotes_and_evicts_old() {
    MemoryPageStore store;
    BufferPool pool(store, 2);

    pool.fetch(1);
    pool.unpin(1);
    pool.fetch(2);
    pool.unpin(2);

    // 命中 page 1：从 old 提升到 young。
    pool.fetch(1);
    pool.unpin(1);

    pool.fetch(3);
    pool.unpin(3);

    check(pool.contains(1), "hot page should survive the scan");
    check(!pool.contains(2), "old page should be evicted");

    const auto stats = pool.stats();
    check(stats.hits >= 1, "page 1 access should be a hit");
    check(stats.evictions >= 1, "one eviction expected");
}

void test_scan_resistance() {
    MemoryPageStore store;
    BufferPool pool(store, 4);

    // 把 page 1 变成热页（第二次访问提升到 young）。
    pool.fetch(1);
    pool.unpin(1);
    pool.fetch(1);
    pool.unpin(1);

    // 顺序扫描 2..6，全部只访问一次。
    for (PageId id = 2; id <= 6; ++id) {
        pool.fetch(id);
        pool.unpin(id);
    }

    check(pool.contains(1), "midpoint LRU should protect the hot page");
    check(!pool.contains(2), "scan pages should be evicted from old");

    const auto stats = pool.stats();
    check(stats.evictions >= 2, "scan should cause evictions");
}

}  // namespace archdesign::test
