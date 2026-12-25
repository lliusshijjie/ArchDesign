// client_router.hpp
//
// 客户端路由器：订阅版本化注册表、本地缓存容灾、Outlier 过滤、局部性溢出与 Panic Mode。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "balancer.hpp"
#include "common.hpp"
#include "outlier_detector.hpp"
#include "registry.hpp"

namespace archdesign {

class ClientRouter {
public:
    ClientRouter(LbPolicy policy, OutlierConfig outlier_cfg = {},
                 LocalityConfig locality_cfg = {}, std::uint64_t seed = 42);

    void attach(ServiceRegistry& registry, const std::string& service);
    void apply_snapshot(const DiscoverySnapshot& snapshot);

    RouteDecision pick(Ms now_ms);
    void mark_started(const std::string& endpoint_id);
    void report(const std::string& endpoint_id, const CallOutcome& outcome, Ms now_ms);

    std::uint64_t current_version() const;
    std::size_t cached_endpoint_count() const;
    bool is_ejected(const std::string& endpoint_id, Ms now_ms) const;

private:
    std::string zone_of(const std::string& endpoint_id) const;

    LoadBalancer balancer_;
    OutlierDetector outlier_;
    LocalityConfig locality_cfg_;
    std::uint64_t current_version_ = 0;
    std::vector<Endpoint> cached_endpoints_;
    double spillover_accum_ = 0.0;
};

}  // namespace archdesign
