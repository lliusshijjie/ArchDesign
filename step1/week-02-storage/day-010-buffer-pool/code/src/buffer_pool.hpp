// buffer_pool.hpp
//
// Day 10 的教学实现：Buffer Pool Manager。
//
// 结构：
//   PageStore（磁盘接口） <- BufferPool -> frames + page table + LRU young/old
//
// 尽量贴近 InnoDB 的关键机制：
//   - 固定大小的 page frame（4 KiB）；
//   - page table: page_id -> frame；
//   - pin count：被使用的页不能被淘汰；
//   - young/old 两段 LRU：新页从 midpoint（old 头部）进入；
//   - 在 old 中被再次访问的页提升到 young；
//   - young 超预算时把尾部降级回 old；
//   - 淘汰 old 尾部（其次 young 尾部），脏页先写回；
//   - flush_all / 统计。
//
// 省略：
//   - latch/并发控制；
//   - flush list + checkpoint + 后台 page cleaner；
//   - doublewrite buffer；
//   - 预读、压缩页、buffer pool instances；
//   - WAL 顺序（Day 09）与真正的崩溃一致性。

#pragma once

#include "page_store.hpp"

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace archdesign {

class BufferPoolFull : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class BufferPool {
private:
    struct Page;
    struct Frame;

public:
    struct Stats {
        std::uint64_t hits = 0;
        std::uint64_t misses = 0;
        std::uint64_t evictions = 0;
        std::uint64_t flushes = 0;
        std::size_t resident = 0;
        std::size_t young = 0;
        std::size_t old = 0;
    };

    // old_blocks_percent 近似 InnoDB 的 innodb_old_blocks_pct：
    // 新页先进入 old 段，避免全表扫描把 hot set 冲掉。
    explicit BufferPool(PageStore& store,
                        std::size_t capacity,
                        std::size_t old_blocks_percent = 37);

    BufferPool(const BufferPool&) = delete;
    BufferPool& operator=(const BufferPool&) = delete;

    // 返回的 Page 处于 pinned 状态；调用方用完必须 unpin。
    Page* fetch(PageId id);

    void unpin(PageId id, bool dirty = false);

    // 返回是否真的写盘（不是 dirty 则 false）。
    bool flush_page(PageId id);

    void flush_all();

    [[nodiscard]] bool contains(PageId id) const;

    [[nodiscard]] std::size_t pin_count(PageId id) const;

    [[nodiscard]] bool dirty(PageId id) const;

    [[nodiscard]] Stats stats() const;

    [[nodiscard]] std::size_t capacity() const noexcept;

private:
    static constexpr PageId kInvalidPageId = static_cast<PageId>(-1);

    struct Page {
        PageId id = kInvalidPageId;
        PageData data{};
        std::size_t pin_count = 0;
        bool dirty = false;
    };

    struct Frame {
        Page page;
        bool in_young = false;
        std::list<Frame*>::iterator lru_it;
    };

    [[nodiscard]] Frame* find_frame(PageId id) const;

    void insert_old_front(Frame* frame);

    void remove_from_lru(Frame* frame);

    void touch(Frame* frame);

    Frame* acquire_frame();

    PageStore& store_;
    const std::size_t capacity_;
    std::size_t old_target_ = 0;
    std::size_t young_target_ = 0;

    std::vector<std::unique_ptr<Frame>> frames_;
    std::vector<Frame*> free_;
    std::unordered_map<PageId, Frame*> page_table_;
    std::list<Frame*> young_;
    std::list<Frame*> old_;
    Stats stats_;
};

} // namespace archdesign
