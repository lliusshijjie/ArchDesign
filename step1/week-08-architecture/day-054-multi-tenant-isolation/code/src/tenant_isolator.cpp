// tenant_isolator.cpp
//
// Day 54 多租户准入隔离器实现。

#include "tenant_isolator.hpp"

#include <algorithm>

namespace archdesign {

TenantIsolator::TenantIsolator(double borrow_pool_rps, double borrow_pool_burst,
                               int global_max_inflight, Ms contention_window_ms)
    : borrow_rps_(std::max(0.0, borrow_pool_rps)),
      borrow_burst_(std::max(0.0, borrow_pool_burst)),
      borrow_tokens_(borrow_burst_),
      global_max_inflight_(std::max(1, global_max_inflight)),
      contention_window_ms_(std::max<Ms>(0, contention_window_ms)) {}

void TenantIsolator::register_tenant(const TenantId& tenant, const TenantQuotaConfig& quota) {
    TenantState st;
    st.quota = quota;
    st.tokens = std::max(0.0, quota.burst_tokens);
    tenants_[tenant] = st;
}

void TenantIsolator::refill_tenant(TenantState& st, Ms now_ms) {
    if (!st.initialized) {
        st.initialized = true;
        st.last_refill_ms = now_ms;
        return;
    }
    if (now_ms > st.last_refill_ms) {
        const double elapsed_sec = static_cast<double>(now_ms - st.last_refill_ms) / 1000.0;
        st.tokens = std::min(st.quota.burst_tokens, st.tokens + elapsed_sec * st.quota.guaranteed_rps);
        st.last_refill_ms = now_ms;
    }
}

void TenantIsolator::refill_borrow(Ms now_ms) {
    if (!borrow_initialized_) {
        borrow_initialized_ = true;
        borrow_last_refill_ms_ = now_ms;
        return;
    }
    if (now_ms > borrow_last_refill_ms_) {
        const double elapsed_sec = static_cast<double>(now_ms - borrow_last_refill_ms_) / 1000.0;
        borrow_tokens_ = std::min(borrow_burst_, borrow_tokens_ + elapsed_sec * borrow_rps_);
        borrow_last_refill_ms_ = now_ms;
    }
}

bool TenantIsolator::has_active_sibling(const TenantId& tenant, Ms now_ms) const {
    for (const auto& [id, st] : tenants_) {
        if (id == tenant) continue;
        if (st.inflight > 0) return true;
        if (st.last_request_ms >= 0 && (now_ms - st.last_request_ms) <= contention_window_ms_) {
            return true;
        }
    }
    return false;
}

AdmissionStatus TenantIsolator::try_acquire(const TenantId& tenant, Ms now_ms) {
    auto it = tenants_.find(tenant);
    if (it == tenants_.end()) {
        return AdmissionStatus::ThrottledQuota;
    }
    auto& st = it->second;
    refill_tenant(st, now_ms);
    refill_borrow(now_ms);
    st.last_request_ms = now_ms;

    if (st.inflight >= st.quota.max_inflight || global_inflight_ >= global_max_inflight_) {
        return AdmissionStatus::ThrottledBulkhead;
    }
    if (st.tokens >= 1.0) {
        st.tokens -= 1.0;
        ++st.inflight;
        ++global_inflight_;
        return AdmissionStatus::AllowedGuaranteed;
    }
    // 仅在无其他兄弟租户争用时才允许借用共享弹性池；一旦兄弟到达立即收回突发额度。
    if (!has_active_sibling(tenant, now_ms) && borrow_tokens_ >= 1.0) {
        borrow_tokens_ -= 1.0;
        ++st.inflight;
        ++global_inflight_;
        return AdmissionStatus::AllowedBorrowed;
    }
    return AdmissionStatus::ThrottledQuota;
}

void TenantIsolator::release(const TenantId& tenant) {
    auto it = tenants_.find(tenant);
    if (it == tenants_.end()) return;
    if (it->second.inflight > 0) {
        --it->second.inflight;
        --global_inflight_;
    }
}

int TenantIsolator::inflight(const TenantId& tenant) const {
    auto it = tenants_.find(tenant);
    return it == tenants_.end() ? 0 : it->second.inflight;
}

}  // namespace archdesign
