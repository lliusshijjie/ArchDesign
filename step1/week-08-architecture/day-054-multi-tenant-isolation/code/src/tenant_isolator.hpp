// tenant_isolator.hpp
//
// Day 54 多租户准入隔离器：保障配额 + 工作守恒弹性借用（争用回收）+ 并发舱壁。

#pragma once

#include <map>
#include <string>

#include "common.hpp"

namespace archdesign {

class TenantIsolator {
public:
    TenantIsolator(double borrow_pool_rps, double borrow_pool_burst, int global_max_inflight,
                   Ms contention_window_ms = 200);

    void register_tenant(const TenantId& tenant, const TenantQuotaConfig& quota);

    AdmissionStatus try_acquire(const TenantId& tenant, Ms now_ms);
    void release(const TenantId& tenant);

    int inflight(const TenantId& tenant) const;
    int global_inflight() const { return global_inflight_; }

private:
    struct TenantState {
        TenantQuotaConfig quota;
        double tokens = 0.0;
        Ms last_refill_ms = 0;
        Ms last_request_ms = -1;
        bool initialized = false;
        int inflight = 0;
    };

    void refill_tenant(TenantState& st, Ms now_ms);
    void refill_borrow(Ms now_ms);
    bool has_active_sibling(const TenantId& tenant, Ms now_ms) const;

    double borrow_rps_ = 0.0;
    double borrow_burst_ = 0.0;
    double borrow_tokens_ = 0.0;
    Ms borrow_last_refill_ms_ = 0;
    bool borrow_initialized_ = false;
    int global_max_inflight_ = 16;
    int global_inflight_ = 0;
    Ms contention_window_ms_ = 200;
    std::map<TenantId, TenantState> tenants_;
};

}  // namespace archdesign
