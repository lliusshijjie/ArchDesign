#include "gateway.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace archdesign {

void ResilientGateway::register_tenant(const std::string& tenant, double capacity,
                                       double refill_per_sec) {
    tenants_.insert_or_assign(tenant, TokenBucket(capacity, refill_per_sec));
}

void ResilientGateway::register_route(const RouteConfig& cfg, std::uint64_t epoch,
                                      std::vector<BackendSpec> backends) {
    auto rs = std::make_unique<RouteState>(cfg);
    (void)rs->pool.update_backends(epoch, std::move(backends));
    routes_[cfg.path] = std::move(rs);
}

bool ResilientGateway::update_route_backends(const std::string& route, std::uint64_t epoch,
                                             std::vector<BackendSpec> backends) {
    auto it = routes_.find(route);
    if (it == routes_.end()) return false;
    return it->second->pool.update_backends(epoch, std::move(backends));
}

GatewayResponse ResilientGateway::handle(const GatewayRequest& req) {
    auto rit = routes_.find(req.route);
    if (rit == routes_.end()) {
        return GatewayResponse{StatusCode::NotFound, "", false, "", 0, false};
    }

    RouteState& rs = *rit->second;
    ++rs.metrics.total_requests;

    if (req.now_ms >= req.deadline_ms) {
        ++rs.metrics.errors;
        return apply_fallback(rs, req.key, StatusCode::DeadlineExceeded, 0, "");
    }

    if (!req.tenant.empty()) {
        auto tit = tenants_.find(req.tenant);
        if (tit != tenants_.end() && !tit->second.allow(req.now_ms)) {
            ++rs.metrics.rate_limited;
            return apply_fallback(rs, req.key, StatusCode::RateLimited, 0, "");
        }
    }

    rs.retry_budget.on_request();

    const int max_attempts = std::max(1, rs.cfg.max_attempts);
    Ms current_ms = req.now_ms;
    std::string last_backend;
    StatusCode last_status = StatusCode::UpstreamError;
    int attempts = 0;

    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        const Ms remaining = req.deadline_ms - current_ms;
        if (remaining <= 0) {
            last_status = StatusCode::DeadlineExceeded;
            break;
        }

        if (!rs.breaker.allow(current_ms)) {
            ++rs.metrics.circuit_open_rejected;
            last_status = StatusCode::CircuitOpen;
            break;
        }

        auto permit = rs.bulkhead.try_acquire();
        if (!permit.has_value()) {
            rs.breaker.release_probe();
            ++rs.metrics.bulkhead_rejected;
            last_status = StatusCode::BulkheadFull;
            break;
        }

        const std::string backend = rs.pool.pick(current_ms, last_backend);
        if (backend.empty()) {
            rs.breaker.release_probe();
            last_status = StatusCode::UpstreamError;
            break;
        }
        last_backend = backend;

        const Ms effective_timeout = std::min(rs.cfg.timeout_ms, remaining);
        ++attempts;
        ++rs.metrics.upstream_calls;
        const BackendCallResult res = rs.pool.invoke(backend, req, effective_timeout, current_ms);
        current_ms += res.latency_ms;

        const bool ok = (res.status == StatusCode::Ok);
        rs.breaker.record(ok, current_ms);

        if (ok) {
            rs.stale_cache[req.key] = res.body;
            ++rs.metrics.ok;
            return GatewayResponse{StatusCode::Ok, res.body, false, backend, attempts,
                                   res.from_idempotency_cache};
        }

        last_status = res.status;
        if (attempt + 1 >= max_attempts) break;
        if (!is_retryable_status(res.status)) break;

        // 仅允许幂等请求或携带幂等键的请求重试，防止双倍扣款。
        const bool safe_to_retry = req.idempotent || !req.idempotency_key.empty();
        if (!safe_to_retry) break;

        if (!rs.retry_budget.try_consume()) break;

        const Ms backoff =
            std::min(rs.cfg.max_backoff_ms, rs.cfg.base_backoff_ms * (1LL << std::min(attempt, 10)));
        if (backoff >= (req.deadline_ms - current_ms)) {
            last_status = StatusCode::DeadlineExceeded;
            break;
        }
        current_ms += backoff;
        ++rs.metrics.retries;
    }

    ++rs.metrics.errors;
    return apply_fallback(rs, req.key, last_status, attempts, last_backend);
}

GatewayResponse ResilientGateway::apply_fallback(RouteState& rs, const std::string& key,
                                                 StatusCode cause, int attempts,
                                                 const std::string& backend_id) {
    if (rs.cfg.fallback_policy == FallbackPolicy::StaleCache) {
        auto it = rs.stale_cache.find(key);
        if (it != rs.stale_cache.end()) {
            ++rs.metrics.degraded;
            return GatewayResponse{StatusCode::Degraded, it->second, true, backend_id, attempts,
                                   false};
        }
    } else if (rs.cfg.fallback_policy == FallbackPolicy::StaticDefault) {
        ++rs.metrics.degraded;
        return GatewayResponse{StatusCode::Degraded, rs.cfg.static_fallback_body, true, backend_id,
                               attempts, false};
    }
    return GatewayResponse{cause, "", false, backend_id, attempts, false};
}

std::optional<Bulkhead::Permit> ResilientGateway::hold_bulkhead_permit(const std::string& route) {
    auto it = routes_.find(route);
    if (it == routes_.end()) return std::nullopt;
    return it->second->bulkhead.try_acquire();
}

void ResilientGateway::set_backend_fault(const std::string& route, const std::string& backend_id,
                                         bool always_fail, int fail_next_n,
                                         bool timeout_after_commit, Ms latency_ms) {
    auto it = routes_.find(route);
    if (it != routes_.end()) {
        it->second->pool.set_backend_fault(backend_id, always_fail, fail_next_n,
                                           timeout_after_commit, latency_ms);
    }
}

const RouteMetrics& ResilientGateway::metrics(const std::string& route) const {
    return routes_.at(route)->metrics;
}

BreakerState ResilientGateway::breaker_state(const std::string& route) const {
    return routes_.at(route)->breaker.state();
}

std::uint64_t ResilientGateway::route_epoch(const std::string& route) const {
    return routes_.at(route)->pool.config_epoch();
}

std::uint64_t ResilientGateway::actual_executions(const std::string& route) const {
    return routes_.at(route)->pool.actual_executions();
}

bool ResilientGateway::is_backend_ejected(const std::string& route, const std::string& backend_id,
                                          Ms now_ms) const {
    return routes_.at(route)->pool.is_ejected(backend_id, now_ms);
}

}  // namespace archdesign
