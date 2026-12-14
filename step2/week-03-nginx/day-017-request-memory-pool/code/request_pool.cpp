#include "request_pool.hpp"

#include <algorithm>
#include <cstring>
#include <new>

namespace {

std::uint8_t* alignPtr(std::uint8_t* p, std::size_t alignment)
{
    const std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(p);
    const std::uintptr_t aligned = (addr + alignment - 1) & ~(alignment - 1);
    return reinterpret_cast<std::uint8_t*>(aligned);
}

} // namespace

RequestPool::RequestPool(std::size_t block_size)
{
    const std::size_t min_size = sizeof(BlockHeader) + 64;
    block_size_ = std::max(block_size, min_size);
    max_small_size_ = block_size_ - sizeof(BlockHeader);
    head_ = allocateBlock(block_size_);
    current_ = head_;
    stats_.block_count = 1;
}

RequestPool::~RequestPool()
{
    destroy();
}

RequestPool::BlockHeader* RequestPool::allocateBlock(std::size_t size)
{
    auto* raw = static_cast<std::uint8_t*>(::operator new(size, std::align_val_t(kAlignment)));
    auto* hdr = new (raw) BlockHeader();
    hdr->raw_base = raw;
    hdr->last = raw + sizeof(BlockHeader);
    hdr->end = raw + size;
    hdr->next = nullptr;
    hdr->failed = 0;
    return hdr;
}

void* RequestPool::palloc(std::size_t size)
{
    if (!head_ || size == 0) {
        return nullptr;
    }
    if (size <= max_small_size_) {
        return pallocSmall(size, true);
    }
    return pallocLarge(size);
}

void* RequestPool::pnalloc(std::size_t size)
{
    if (!head_ || size == 0) {
        return nullptr;
    }
    if (size <= max_small_size_) {
        return pallocSmall(size, false);
    }
    return pallocLarge(size);
}

void* RequestPool::pcalloc(std::size_t size)
{
    void* ptr = palloc(size);
    if (ptr != nullptr) {
        std::memset(ptr, 0, size);
    }
    return ptr;
}

void* RequestPool::pallocSmall(std::size_t size, bool align)
{
    BlockHeader* p = current_;
    do {
        std::uint8_t* m = align ? alignPtr(p->last, kAlignment) : p->last;
        if (m <= p->end && static_cast<std::size_t>(p->end - m) >= size) {
            p->last = m + size;
            ++stats_.small_allocs;
            return m;
        }
        p = p->next;
    } while (p != nullptr);

    return pallocBlock(size);
}

void* RequestPool::pallocBlock(std::size_t size)
{
    BlockHeader* fresh = allocateBlock(block_size_);
    std::uint8_t* m = alignPtr(fresh->last, kAlignment);
    fresh->last = m + size;

    BlockHeader* p = current_;
    while (p->next != nullptr) {
        ++p->failed;
        if (p->failed > 4) {
            current_ = p->next;
            ++stats_.current_advances;
        }
        p = p->next;
    }
    ++p->failed;
    if (p->failed > 4) {
        current_ = fresh;
        ++stats_.current_advances;
    }

    p->next = fresh;
    ++stats_.block_count;
    ++stats_.small_allocs;
    return m;
}

void* RequestPool::pallocLarge(std::size_t size)
{
    void* buf = ::operator new(size, std::align_val_t(kAlignment));
    ++stats_.large_allocs;
    ++stats_.large_active;

    int probes = 0;
    for (LargeNode* node = large_; node != nullptr; node = node->next) {
        if (node->alloc == nullptr) {
            node->alloc = buf;
            ++stats_.large_slot_reuses;
            return buf;
        }
        if (++probes >= 4) {
            break;
        }
    }

    auto* node = static_cast<LargeNode*>(pallocSmall(sizeof(LargeNode), true));
    node->alloc = buf;
    node->next = large_;
    large_ = node;
    return buf;
}

bool RequestPool::pfree(void* ptr)
{
    if (!head_ || ptr == nullptr) {
        return false;
    }
    for (LargeNode* node = large_; node != nullptr; node = node->next) {
        if (node->alloc == ptr) {
            ::operator delete(node->alloc, std::align_val_t(kAlignment));
            node->alloc = nullptr;
            --stats_.large_active;
            ++stats_.large_freed_early;
            return true;
        }
    }
    return false;
}

bool RequestPool::addCleanup(CleanupFn fn, void* data)
{
    if (!head_ || fn == nullptr) {
        return false;
    }
    auto* node = static_cast<CleanupNode*>(palloc(sizeof(CleanupNode)));
    node->handler = fn;
    node->data = data;
    node->next = cleanup_;
    cleanup_ = node;
    ++stats_.cleanup_registered;
    return true;
}

void* RequestPool::addCleanupWithData(CleanupFn fn, std::size_t data_size)
{
    if (!head_ || fn == nullptr || data_size == 0) {
        return nullptr;
    }
    void* data = pcalloc(data_size);
    if (!addCleanup(fn, data)) {
        return nullptr;
    }
    return data;
}

void RequestPool::freeLargeChain()
{
    for (LargeNode* node = large_; node != nullptr; node = node->next) {
        if (node->alloc != nullptr) {
            ::operator delete(node->alloc, std::align_val_t(kAlignment));
            node->alloc = nullptr;
            --stats_.large_active;
        }
    }
    large_ = nullptr;
}

void RequestPool::reset()
{
    if (!head_) {
        return;
    }
    // Mirrors ngx_reset_pool: free large blocks and rewind small chunks without invoking cleanup handlers.
    freeLargeChain();
    for (BlockHeader* b = head_; b != nullptr; b = b->next) {
        b->last = b->raw_base + sizeof(BlockHeader);
        b->failed = 0;
    }
    current_ = head_;
}

void RequestPool::destroy()
{
    if (!head_) {
        return;
    }

    // Step 1: Execute cleanup callbacks in LIFO order while pool memory is still readable.
    for (CleanupNode* c = cleanup_; c != nullptr; c = c->next) {
        if (c->handler != nullptr) {
            c->handler(c->data);
            ++stats_.cleanup_executed;
        }
    }
    cleanup_ = nullptr;

    // Step 2: Free remaining large allocations.
    freeLargeChain();

    // Step 3: Free small chunk chain.
    BlockHeader* b = head_;
    while (b != nullptr) {
        BlockHeader* next = b->next;
        std::uint8_t* raw = b->raw_base;
        ::operator delete(raw, std::align_val_t(kAlignment));
        b = next;
    }
    head_ = nullptr;
    current_ = nullptr;
}
