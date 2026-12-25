// quota_store.hpp
//
// 模拟 Redis + Lua 原子脚本的中心配额存储：单次扣减与批量租约预取。

#pragma once

#include <cstdint>
#include <map>
#include <string>

#include "common.hpp"

namespace archdesign {

struct BatchGrant {
    bool reachable = true;
    double granted = 0.0;
    double server_remaining = 0.0;
    Ms retry_after_ms = 0;
};

class CentralQuotaStore {
public:
    RateLimitDecision eval_allow(const std::string& key, Ms now_ms, const TokenBucketConfig& cfg,
                                 double cost = 1.0);
    BatchGrant eval_acquire_batch(const std::string& key, Ms now_ms, const TokenBucketConfig& cfg,
                                  double requested);

    void set_reachable(bool reachable);
    bool reachable() const;
    std::uint64_t rpc_count() const;
    void reset_rpc_count();

private:
    struct BucketState {
        double tokens = 0.0;
        Ms last_refill_ms = 0;
        bool initialized = false;
    };

    BucketState& refill_bucket(const std::string& key, Ms now_ms, const TokenBucketConfig& cfg);

    bool reachable_ = true;
    std::uint64_t rpc_count_ = 0;
    std::map<std::string, BucketState> buckets_;
};

}  // namespace archdesign
