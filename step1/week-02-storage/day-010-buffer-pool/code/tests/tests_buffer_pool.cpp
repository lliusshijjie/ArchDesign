// tests_buffer_pool.cpp
//
// Day 10 的 Buffer Pool 测试：命中、淘汰、pin、young/old、脏页回写。

#include "test_support.hpp"
#include "buffer_pool.hpp"

#include <cstddef>
#include <stdexcept>

namespace archdesign::test {

using archdesign::BufferPool;
using archdesign::BufferPoolFull;
using archdesign::MemoryPageStore;
using archdesign::PageData;

void test_load_modify_evict_reload() {
    MemoryPageStore store;
    PageData initial{};
    initial[0] = std::byte{0x11};
    store.write(1, initial);

    BufferPool pool(store, 2);

    auto* page = pool.fetch(1);
    check(page->data[0] == std::byte{0x11}, "initial page content");
    page->data[5] = std::byte{0x22};
    pool.unpin(1, true);

    pool.fetch(2);
    pool.unpin(2);

    pool.fetch(3);
    pool.unpin(3);

    check(!pool.contains(1), "page 1 should be evicted");
    check(pool.contains(2), "page 2 should remain resident");

    auto* reloaded = pool.fetch(1);
    check(reloaded->data[5] == std::byte{0x22},
          "dirty page should be written before eviction");
    pool.unpin(1);

    const auto stats = pool.stats();
    check(stats.misses >= 4, "all loads should be misses");
    check(stats.evictions >= 1, "at least one eviction");
    check(stats.flushes >= 1, "dirty eviction should flush");

    pool.flush_all();
}

void test_pin_blocks_eviction() {
    MemoryPageStore store;
    BufferPool pool(store, 1);

    pool.fetch(7);

    bool full = false;
    try {
        pool.fetch(8);
    } catch (const BufferPoolFull&) {
        full = true;
    }
    check(full, "pinned page must not be evicted");

    pool.unpin(7);
    auto* page = pool.fetch(8);
    check(page->id == 8, "fetch should succeed after unpin");
    pool.unpin(8);
}

void test_flush_all() {
    MemoryPageStore store;
    BufferPool pool(store, 2);

    auto* page1 = pool.fetch(1);
    page1->data[0] = std::byte{0xAB};
    pool.unpin(1, true);

    auto* page2 = pool.fetch(2);
    page2->data[0] = std::byte{0xCD};
    pool.unpin(2, true);

    pool.flush_all();

    check(store.get(1)[0] == std::byte{0xAB}, "page 1 should be flushed");
    check(store.get(2)[0] == std::byte{0xCD}, "page 2 should be flushed");
    check(!pool.dirty(1) && !pool.dirty(2), "flush should clear dirty flags");
    check(pool.stats().flushes == 2, "two dirty pages should be flushed");
}

}  // namespace archdesign::test
