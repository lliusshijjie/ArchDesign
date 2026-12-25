// distributed_quota.hpp
//
// 分布式配额客户端（本地批量租约 + FailOpen/FailClosed 降级）与多租户全局+单租户配额管理器。

#pragma once

#include <map>
#include <optional>
#include <string>

#include "common.hpp"
#include "limiters.hpp"
#include "quota_store.hpp"

namespace archdesign {

class DistributedQuotaClient {
public:
    DistributedQuotaClient(CentralQuotaStore& store, std::string key, TokenBucketConfig server_cfg,
                           QuotaBatchConfig batch_cfg = {});

    RateLimitDecision allow(Ms now_ms, double cost = 1.0);
    double local_tokens() const;
    Ms lease_expires_at() const;

private:
    CentralQuotaStore& store_;
    std::string key_;
    TokenBucketConfig server_cfg_;
    QuotaBatchConfig batch_cfg_;
    std::optional<TokenBucketLimiter> fallback_limiter_;

    double local_tokens_ = 0.0;
    Ms lease_expires_at_ms_ = 0;
};

class TenantQuotaManager {
public:
    explicit TenantQuotaManager(TokenBucketConfig global_cfg);

    void set_tenant_limit(const std::string& tenant, TokenBucketConfig cfg);
    RateLimitDecision allow(const std::string& tenant, Ms now_ms, double cost = 1.0);

private:
    TokenBucketLimiter global_limiter_;
    std::map<std::string, TokenBucketLimiter> tenant_limiters_;
};

}  // namespace archdesign
