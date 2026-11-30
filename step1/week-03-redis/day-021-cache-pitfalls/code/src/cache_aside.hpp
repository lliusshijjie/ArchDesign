// cache_aside.hpp
//
// Cache-Aside 的“带护栏”版本：
//   - 负缓存 + Bloom：防穿透
//   - singleflight：防同一 key 的击穿
//   - 逻辑过期 + stale-while-revalidate：防热 key 过期瞬间的尖刺
//   - TTL jitter：防雪崩
//   - DB 失败时可选返回 stale：降级
//
// 写路径采用 cache-aside 的“先更新 DB，再删除 cache”；这里不试图隐藏
// “删缓存失败/并发回填”的经典竞态，文章会专门讲边界。

#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>

#include "bloom.hpp"
#include "common.hpp"
#include "database.hpp"
#include "lru_cache.hpp"
#include "singleflight.hpp"

namespace archdesign {

struct CacheConfig {
    std::size_t capacity = 128;
    i64 ttl_ms = 1000;
    i64 stale_window_ms = 0;   // >0 时，逻辑过期后仍可返回旧值
    i64 negative_ttl_ms = 500;
    i64 jitter_ms = 0;
    bool use_bloom = true;
    bool serve_stale = true;
    std::uint32_t seed = 42;
};

struct LookupResult {
    bool found = false;
    std::string value;
    bool stale = false;
    bool degraded = false;
};

struct CacheStats {
    u64 hits = 0;
    u64 misses = 0;
    u64 db_loads = 0;
    u64 negative_hits = 0;
    u64 stale_served = 0;
    u64 degraded = 0;
    u64 penetration_prevented = 0;
    u64 writes = 0;
};

class CacheAside {
public:
    CacheAside(Database& db, CacheConfig config);

    LookupResult get(const std::string& key, i64 now_ms);
    void set(const std::string& key, std::string value, i64 now_ms);
    bool del(const std::string& key);

    // 强制回源；用于 stale-while-revalidate 的后台刷新。
    void refresh(const std::string& key, i64 now_ms);

    std::optional<CacheEntry> peek(const std::string& key) const;
    CacheStats stats() const;
    std::size_t cache_size() const;
    const CacheConfig& config() const;

private:
    CacheEntry make_positive(std::string value, i64 now_ms);
    void cache_negative(const std::string& key, i64 now_ms);

    Database& db_;
    CacheConfig config_;
    LruCache cache_;
    BloomFilter bloom_;
    SingleFlight flight_;
    mutable std::mutex mu_;
    std::mt19937 rng_;

    std::atomic<u64> hits_{0};
    std::atomic<u64> misses_{0};
    std::atomic<u64> db_loads_{0};
    std::atomic<u64> negative_hits_{0};
    std::atomic<u64> stale_served_{0};
    std::atomic<u64> degraded_{0};
    std::atomic<u64> penetration_prevented_{0};
    std::atomic<u64> writes_{0};
};

}  // namespace archdesign
