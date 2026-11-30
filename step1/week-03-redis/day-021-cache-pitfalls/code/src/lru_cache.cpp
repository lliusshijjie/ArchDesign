#include "lru_cache.hpp"

#include <utility>

namespace archdesign {

LruCache::LruCache(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

std::optional<CacheEntry> LruCache::get(std::string_view key, i64 now_ms,
                                        bool include_expired) {
    auto it = index_.find(std::string(key));
    if (it == index_.end()) {
        ++misses_;
        return std::nullopt;
    }

    List::iterator node = it->second;
    if (now_ms >= node->entry.expire_at_ms) {
        if (!include_expired) {
            ++expired_;
            ++misses_;
            items_.erase(node);
            index_.erase(it);
            return std::nullopt;
        }
        // 降级读取：返回过期项，但不把它当成正常命中，也不移动 LRU。
        return node->entry;
    }

    ++hits_;
    items_.splice(items_.begin(), items_, node);
    return node->entry;
}

std::optional<CacheEntry> LruCache::peek(std::string_view key) const {
    auto it = index_.find(std::string(key));
    if (it == index_.end()) return std::nullopt;
    return it->second->entry;
}

void LruCache::set(std::string key, CacheEntry entry) {
    auto it = index_.find(key);
    if (it != index_.end()) {
        it->second->entry = std::move(entry);
        items_.splice(items_.begin(), items_, it->second);
        return;
    }

    items_.push_front(Node{std::move(key), std::move(entry)});
    index_[items_.front().key] = items_.begin();
    if (items_.size() > capacity_) {
        auto last = std::prev(items_.end());
        index_.erase(last->key);
        items_.erase(last);
        ++evictions_;
    }
}

bool LruCache::erase(std::string_view key) {
    auto it = index_.find(std::string(key));
    if (it == index_.end()) return false;
    items_.erase(it->second);
    index_.erase(it);
    return true;
}

void LruCache::clear() {
    items_.clear();
    index_.clear();
}

std::size_t LruCache::size() const { return items_.size(); }

std::size_t LruCache::capacity() const { return capacity_; }

u64 LruCache::hits() const { return hits_; }

u64 LruCache::misses() const { return misses_; }

u64 LruCache::evictions() const { return evictions_; }

u64 LruCache::expired() const { return expired_; }

}  // namespace archdesign
