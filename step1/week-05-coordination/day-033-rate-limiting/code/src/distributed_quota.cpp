#include "distributed_quota.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace archdesign {

DistributedQuotaClient::DistributedQuotaClient(CentralQuotaStore& store, std::string key,
                                               TokenBucketConfig server_cfg,
                                               QuotaBatchConfig batch_cfg)
    : store_(store),
      key_(std::move(key)),
      server_cfg_(server_cfg),
      batch_cfg_(batch_cfg) {
    if (batch_cfg_.fallback_local_capacity > 0.0) {
        fallback_limiter_.emplace(TokenBucketConfig{batch_cfg_.fallback_local_capacity,
                                                    batch_cfg_.fallback_refill_per_sec});
    }
}

RateLimitDecision DistributedQuotaClient::allow(Ms now_ms, double cost) {
    // 租约过期则清空本地预取令牌，避免时钟漂移/宕机后超发。
    if (now_ms >= lease_expires_at_ms_) {
        local_tokens_ = 0.0;
    }

    if (local_tokens_ + 1e-9 >= cost) {
        local_tokens_ = std::max(0.0, local_tokens_ - cost);
        return RateLimitDecision{true, local_tokens_, 0, false};
    }

    const double need = std::max(batch_cfg_.batch_size, std::ceil(cost));
    const BatchGrant grant = store_.eval_acquire_batch(key_, now_ms, server_cfg_, need);
    if (!grant.reachable) {
        if (batch_cfg_.fail_mode == FailMode::FailOpen) {
            if (fallback_limiter_.has_value()) {
                RateLimitDecision d = fallback_limiter_->allow(now_ms, cost);
                d.from_fallback = true;
                return d;
            }
            return RateLimitDecision{true, 0.0, 0, true};
        }
        return RateLimitDecision{false, 0.0, 100, true};
    }

    if (grant.granted > 0.0) {
        local_tokens_ += grant.granted;
        lease_expires_at_ms_ = now_ms + batch_cfg_.lease_ttl_ms;
    }
    if (local_tokens_ + 1e-9 >= cost) {
        local_tokens_ = std::max(0.0, local_tokens_ - cost);
        return RateLimitDecision{true, local_tokens_, 0, false};
    }
    return RateLimitDecision{false, local_tokens_, std::max<Ms>(1, grant.retry_after_ms), false};
}

double DistributedQuotaClient::local_tokens() const { return local_tokens_; }

Ms DistributedQuotaClient::lease_expires_at() const { return lease_expires_at_ms_; }

TenantQuotaManager::TenantQuotaManager(TokenBucketConfig global_cfg)
    : global_limiter_(global_cfg) {}

void TenantQuotaManager::set_tenant_limit(const std::string& tenant, TokenBucketConfig cfg) {
    tenant_limiters_.insert_or_assign(tenant, TokenBucketLimiter(cfg));
}

RateLimitDecision TenantQuotaManager::allow(const std::string& tenant, Ms now_ms, double cost) {
    auto it = tenant_limiters_.find(tenant);
    if (it == tenant_limiters_.end()) {
        return RateLimitDecision{false, 0.0, 0, false};
    }
    // 原子双检：一方不满足时不消耗另一方的令牌。
    if (!it->second.can_allow(now_ms, cost)) {
        return RateLimitDecision{false, it->second.available_tokens(now_ms), 1, false};
    }
    if (!global_limiter_.can_allow(now_ms, cost)) {
        return RateLimitDecision{false, global_limiter_.available_tokens(now_ms), 1, false};
    }
    (void)it->second.allow(now_ms, cost);
    (void)global_limiter_.allow(now_ms, cost);
    return RateLimitDecision{true, std::min(it->second.available_tokens(now_ms),
                                            global_limiter_.available_tokens(now_ms)),
                             0, false};
}

}  // namespace archdesign
