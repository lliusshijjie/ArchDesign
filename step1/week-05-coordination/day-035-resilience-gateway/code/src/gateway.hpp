// gateway.hpp
//
// 韧性网关：组合租户限流、配置版本 Fencing、Outlier 摘除、Deadline、
// 幂等重试 + 预算、熔断器、舱壁隔离与分级降级（FailFast / StaticDefault / StaleCache）。

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"
#include "protection.hpp"
#include "upstream_pool.hpp"

namespace archdesign {

class ResilientGateway {
public:
    void register_tenant(const std::string& tenant, double capacity, double refill_per_sec);
    void register_route(const RouteConfig& cfg, std::uint64_t epoch,
                        std::vector<BackendSpec> backends);
    bool update_route_backends(const std::string& route, std::uint64_t epoch,
                               std::vector<BackendSpec> backends);

    GatewayResponse handle(const GatewayRequest& req);

    // 故障注入与状态查询辅助方法。
    std::optional<Bulkhead::Permit> hold_bulkhead_permit(const std::string& route);
    void set_backend_fault(const std::string& route, const std::string& backend_id,
                           bool always_fail, int fail_next_n = 0,
                           bool timeout_after_commit = false, Ms latency_ms = 5);
    const RouteMetrics& metrics(const std::string& route) const;
    BreakerState breaker_state(const std::string& route) const;
    std::uint64_t route_epoch(const std::string& route) const;
    std::uint64_t actual_executions(const std::string& route) const;
    bool is_backend_ejected(const std::string& route, const std::string& backend_id,
                            Ms now_ms) const;

private:
    struct RouteState {
        RouteConfig cfg;
        UpstreamPool pool;
        CircuitBreaker breaker;
        Bulkhead bulkhead;
        RetryBudget retry_budget;
        RouteMetrics metrics;
        std::map<std::string, std::string> stale_cache;

        explicit RouteState(const RouteConfig& c)
            : cfg(c),
              pool(c.outlier_consecutive_errors, c.outlier_ejection_ms,
                   c.outlier_max_ejection_percent),
              breaker(c.cb_window, c.cb_min_calls, c.cb_fail_rate, c.cb_open_ms,
                      c.cb_half_open_probes),
              bulkhead(c.max_concurrent),
              retry_budget(c.retry_max_tokens, c.retry_ratio, c.retry_initial_tokens) {}
    };

    GatewayResponse apply_fallback(RouteState& rs, const std::string& key, StatusCode cause,
                                   int attempts, const std::string& backend_id);

    std::map<std::string, TokenBucket> tenants_;
    std::map<std::string, std::unique_ptr<RouteState>> routes_;
};

}  // namespace archdesign
