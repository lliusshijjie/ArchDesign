// redis_lock.hpp
//
// 单机 Redis SET NX PX 锁：对比 unsafe unlock 与 owner-checked 安全解锁/续租。

#pragma once

#include <map>
#include <optional>
#include <string>

#include "common.hpp"

namespace archdesign {

class RedisLockService {
public:
    bool set_nx_px(const std::string& key, const std::string& owner, Ms ttl_ms, Ms now_ms);
    bool renew(const std::string& key, const std::string& owner, Ms ttl_ms, Ms now_ms);
    bool unlock_safe(const std::string& key, const std::string& owner, Ms now_ms);
    void unlock_unsafe(const std::string& key);
    std::optional<std::string> owner_of(const std::string& key, Ms now_ms);

private:
    struct Entry {
        std::string owner;
        Ms expires_at_ms = 0;
    };

    void evict_if_expired(const std::string& key, Ms now_ms);

    std::map<std::string, Entry> locks_;
};

}  // namespace archdesign
