// etcd_lock.hpp
//
// 模拟 etcd Lease + 原子事务（IF create_revision(key)==0 THEN PUT）：输出单调 fencing token。

#pragma once

#include <map>
#include <optional>
#include <string>

#include "common.hpp"

namespace archdesign {

class EtcdLockService {
public:
    LeaseId grant_lease(Ms ttl_ms, Ms now_ms);
    bool keepalive(LeaseId lease_id, Ms now_ms);
    bool revoke_lease(LeaseId lease_id, Ms now_ms);
    void expire_leases(Ms now_ms);

    LockResult try_lock(const std::string& key, const std::string& owner, LeaseId lease_id,
                        Ms now_ms);
    bool unlock(const std::string& key, const std::string& owner, LeaseId lease_id, Ms now_ms);
    std::optional<std::string> holder_of(const std::string& key, Ms now_ms);

private:
    struct Lease {
        Ms ttl_ms = 0;
        Ms expires_at_ms = 0;
        bool active = true;
    };

    struct KeyEntry {
        std::string owner;
        LeaseId lease_id = 0;
        FencingToken create_revision = 0;
    };

    LeaseId next_lease_id_ = 1;
    FencingToken revision_ = 1;
    std::map<LeaseId, Lease> leases_;
    std::map<std::string, KeyEntry> keys_;
};

}  // namespace archdesign
