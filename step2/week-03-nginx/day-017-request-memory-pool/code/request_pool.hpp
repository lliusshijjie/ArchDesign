#pragma once

#include <cstddef>
#include <cstdint>

struct PoolStats {
    std::size_t block_count = 0;
    std::size_t small_allocs = 0;
    std::size_t large_allocs = 0;
    std::size_t large_active = 0;
    std::size_t large_freed_early = 0;
    std::size_t large_slot_reuses = 0;
    std::size_t current_advances = 0;
    std::size_t cleanup_registered = 0;
    std::size_t cleanup_executed = 0;
};

using CleanupFn = void (*)(void*);

class RequestPool {
public:
    static constexpr std::size_t kAlignment = 16;

    explicit RequestPool(std::size_t block_size = 512);
    ~RequestPool();

    RequestPool(const RequestPool&) = delete;
    RequestPool& operator=(const RequestPool&) = delete;

    void* palloc(std::size_t size);
    void* pnalloc(std::size_t size);
    void* pcalloc(std::size_t size);
    bool pfree(void* ptr);

    bool addCleanup(CleanupFn fn, void* data);
    void* addCleanupWithData(CleanupFn fn, std::size_t data_size);

    void reset();
    void destroy();

    bool isAlive() const { return head_ != nullptr; }
    std::size_t maxSmallSize() const { return max_small_size_; }
    const PoolStats& stats() const { return stats_; }

    const void* currentBlockPtr() const { return current_; }
    const void* headBlockPtr() const { return head_; }

private:
    struct BlockHeader {
        std::uint8_t* last = nullptr;
        std::uint8_t* end = nullptr;
        BlockHeader* next = nullptr;
        std::size_t failed = 0;
        std::uint8_t* raw_base = nullptr;
    };

    struct LargeNode {
        LargeNode* next = nullptr;
        void* alloc = nullptr;
    };

    struct CleanupNode {
        CleanupFn handler = nullptr;
        void* data = nullptr;
        CleanupNode* next = nullptr;
    };

    BlockHeader* allocateBlock(std::size_t size);
    void* pallocSmall(std::size_t size, bool align);
    void* pallocBlock(std::size_t size);
    void* pallocLarge(std::size_t size);
    void freeLargeChain();

    std::size_t block_size_ = 512;
    std::size_t max_small_size_ = 0;
    BlockHeader* head_ = nullptr;
    BlockHeader* current_ = nullptr;
    LargeNode* large_ = nullptr;
    CleanupNode* cleanup_ = nullptr;
    PoolStats stats_;
};
