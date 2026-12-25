#include "redis_lock.hpp"

namespace archdesign {

void RedisLockService::evict_if_expired(const std::string& key, Ms now_ms) {
    auto it = locks_.find(key);
    if (it != locks_.end() && now_ms >= it->second.expires_at_ms) {
        locks_.erase(it);
    }
}

bool RedisLockService::set_nx_px(const std::string& key, const std::string& owner, Ms ttl_ms,
                                 Ms now_ms) {
    evict_if_expired(key, now_ms);
    if (locks_.count(key) != 0) return false;
    locks_[key] = Entry{owner, now_ms + ttl_ms};
    return true;
}

bool RedisLockService::renew(const std::string& key, const std::string& owner, Ms ttl_ms,
                             Ms now_ms) {
    evict_if_expired(key, now_ms);
    auto it = locks_.find(key);
    if (it == locks_.end() || it->second.owner != owner) return false;
    it->second.expires_at_ms = now_ms + ttl_ms;
    return true;
}

bool RedisLockService::unlock_safe(const std::string& key, const std::string& owner, Ms now_ms) {
    evict_if_expired(key, now_ms);
    auto it = locks_.find(key);
    if (it == locks_.end() || it->second.owner != owner) return false;
    locks_.erase(it);
    return true;
}

void RedisLockService::unlock_unsafe(const std::string& key) { locks_.erase(key); }

std::optional<std::string> RedisLockService::owner_of(const std::string& key, Ms now_ms) {
    evict_if_expired(key, now_ms);
    auto it = locks_.find(key);
    if (it == locks_.end()) return std::nullopt;
    return it->second.owner;
}

}  // namespace archdesign
