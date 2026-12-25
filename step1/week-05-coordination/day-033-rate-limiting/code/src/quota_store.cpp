#include "quota_store.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

CentralQuotaStore::BucketState& CentralQuotaStore::refill_bucket(const std::string& key,
                                                                 Ms now_ms,
                                                                 const TokenBucketConfig& cfg) {
    BucketState& b = buckets_[key];
    if (!b.initialized) {
        b.initialized = true;
        b.tokens = std::max(0.0, cfg.capacity);
        b.last_refill_ms = now_ms;
        return b;
    }
    if (now_ms > b.last_refill_ms && cfg.refill_per_sec > 0.0) {
        const double elapsed_sec = static_cast<double>(now_ms - b.last_refill_ms) / 1000.0;
        b.tokens = std::min(cfg.capacity, b.tokens + elapsed_sec * cfg.refill_per_sec);
        b.last_refill_ms = now_ms;
    }
    return b;
}

RateLimitDecision CentralQuotaStore::eval_allow(const std::string& key, Ms now_ms,
                                                const TokenBucketConfig& cfg, double cost) {
    ++rpc_count_;
    if (!reachable_) return RateLimitDecision{false, 0.0, 0, true};

    BucketState& b = refill_bucket(key, now_ms, cfg);
    if (b.tokens + 1e-9 >= cost) {
        b.tokens = std::max(0.0, b.tokens - cost);
        return RateLimitDecision{true, b.tokens, 0, false};
    }
    Ms retry = 1;
    if (cfg.refill_per_sec > 0.0) {
        retry = static_cast<Ms>(std::ceil(((cost - b.tokens) / cfg.refill_per_sec) * 1000.0));
    }
    return RateLimitDecision{false, b.tokens, std::max<Ms>(1, retry), false};
}

BatchGrant CentralQuotaStore::eval_acquire_batch(const std::string& key, Ms now_ms,
                                                 const TokenBucketConfig& cfg, double requested) {
    ++rpc_count_;
    if (!reachable_) return BatchGrant{false, 0.0, 0.0, 0};

    BucketState& b = refill_bucket(key, now_ms, cfg);
    const double grant = std::min(std::max(0.0, requested), std::floor(b.tokens + 1e-9));
    if (grant >= 1.0) {
        b.tokens = std::max(0.0, b.tokens - grant);
        return BatchGrant{true, grant, b.tokens, 0};
    }
    Ms retry = 1;
    if (cfg.refill_per_sec > 0.0) {
        retry = static_cast<Ms>(std::ceil(((1.0 - b.tokens) / cfg.refill_per_sec) * 1000.0));
    }
    return BatchGrant{true, 0.0, b.tokens, std::max<Ms>(1, retry)};
}

void CentralQuotaStore::set_reachable(bool reachable) { reachable_ = reachable; }

bool CentralQuotaStore::reachable() const { return reachable_; }

std::uint64_t CentralQuotaStore::rpc_count() const { return rpc_count_; }

void CentralQuotaStore::reset_rpc_count() { rpc_count_ = 0; }

}  // namespace archdesign
