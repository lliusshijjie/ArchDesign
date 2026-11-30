// lru_cache.hpp
//
// 有界 LRU + 硬 TTL + 逻辑过期（stale_at）。
//
// hard expire_at：到点后缓存项可以被移除；
// logical stale_at：到点后仍可返回旧值，同时触发刷新（stale-while-revalidate）。

#pragma once

#include <cstddef>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "common.hpp"

namespace archdesign {

struct CacheEntry {
    std::string value;
    i64 expire_at_ms = 0;
    i64 stale_at_ms = 0;
    bool negative = false;
};

class LruCache {
public:
    explicit LruCache(std::size_t capacity);

    // include_expired=true 时连过期项也返回（用于降级/诊断），但不移动 LRU。
    std::optional<CacheEntry> get(std::string_view key, i64 now_ms, bool include_expired = false);
    std::optional<CacheEntry> peek(std::string_view key) const;
    void set(std::string key, CacheEntry entry);
    bool erase(std::string_view key);
    void clear();

    std::size_t size() const;
    std::size_t capacity() const;
    u64 hits() const;
    u64 misses() const;
    u64 evictions() const;
    u64 expired() const;

private:
    struct Node {
        std::string key;
        CacheEntry entry;
    };
    using List = std::list<Node>;

    List items_;
    std::unordered_map<std::string, List::iterator> index_;
    std::size_t capacity_;
    u64 hits_ = 0;
    u64 misses_ = 0;
    u64 evictions_ = 0;
    u64 expired_ = 0;
};

}  // namespace archdesign
