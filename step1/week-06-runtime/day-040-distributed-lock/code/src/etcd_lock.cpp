#include "etcd_lock.hpp"

#include <algorithm>
#include <vector>

namespace archdesign {

LeaseId EtcdLockService::grant_lease(Ms ttl_ms, Ms now_ms) {
    const LeaseId id = next_lease_id_++;
    leases_[id] = Lease{std::max<Ms>(1, ttl_ms), now_ms + std::max<Ms>(1, ttl_ms), true};
    return id;
}

bool EtcdLockService::keepalive(LeaseId lease_id, Ms now_ms) {
    expire_leases(now_ms);
    auto it = leases_.find(lease_id);
    if (it == leases_.end() || !it->second.active) return false;
    it->second.expires_at_ms = now_ms + it->second.ttl_ms;
    return true;
}

bool EtcdLockService::revoke_lease(LeaseId lease_id, Ms now_ms) {
    (void)now_ms;
    auto it = leases_.find(lease_id);
    if (it == leases_.end() || !it->second.active) return false;
    it->second.active = false;
    for (auto kit = keys_.begin(); kit != keys_.end();) {
        if (kit->second.lease_id == lease_id) {
            kit = keys_.erase(kit);
        } else {
            ++kit;
        }
    }
    return true;
}

void EtcdLockService::expire_leases(Ms now_ms) {
    std::vector<LeaseId> expired;
    for (auto& [id, lease] : leases_) {
        if (lease.active && now_ms >= lease.expires_at_ms) {
            lease.active = false;
            expired.push_back(id);
        }
    }
    if (expired.empty()) return;
    for (auto kit = keys_.begin(); kit != keys_.end();) {
        if (std::find(expired.begin(), expired.end(), kit->second.lease_id) != expired.end()) {
            kit = keys_.erase(kit);
        } else {
            ++kit;
        }
    }
}

LockResult EtcdLockService::try_lock(const std::string& key, const std::string& owner,
                                     LeaseId lease_id, Ms now_ms) {
    expire_leases(now_ms);
    auto lit = leases_.find(lease_id);
    if (lit == leases_.end() || !lit->second.active) {
        return LockResult{false, owner, lease_id, 0, 0};
    }
    // 原子 txn: IF create_revision(key) == 0 THEN PUT
    if (keys_.count(key) != 0) {
        return LockResult{false, owner, lease_id, 0, 0};
    }
    const FencingToken rev = revision_++;
    keys_[key] = KeyEntry{owner, lease_id, rev};
    return LockResult{true, owner, lease_id, rev, lit->second.expires_at_ms - now_ms};
}

bool EtcdLockService::unlock(const std::string& key, const std::string& owner, LeaseId lease_id,
                             Ms now_ms) {
    expire_leases(now_ms);
    auto it = keys_.find(key);
    if (it == keys_.end() || it->second.owner != owner || it->second.lease_id != lease_id) {
        return false;
    }
    keys_.erase(it);
    return true;
}

std::optional<std::string> EtcdLockService::holder_of(const std::string& key, Ms now_ms) {
    expire_leases(now_ms);
    auto it = keys_.find(key);
    if (it == keys_.end()) return std::nullopt;
    return it->second.owner;
}

}  // namespace archdesign
