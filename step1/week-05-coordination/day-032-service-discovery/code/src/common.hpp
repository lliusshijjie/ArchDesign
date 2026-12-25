// common.hpp
//
// 服务发现与负载均衡的最小类型：Endpoint、Snapshot、LB 策略、Outlier 与局部性配置。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace archdesign {

using Ms = std::int64_t;

struct Endpoint {
    std::string id;
    std::string address;
    std::string zone = "zone-a";
    int weight = 1;
    bool healthy = true;
};

struct DiscoverySnapshot {
    std::string service;
    std::uint64_t version = 0;
    std::vector<Endpoint> endpoints;
};

enum class LbPolicy {
    PickFirst,
    RoundRobin,
    SmoothWeightedRR,
    PowerOfTwoChoices
};

struct OutlierConfig {
    int consecutive_errors = 3;
    int min_requests = 10;
    double error_rate_threshold = 0.5;
    Ms base_ejection_ms = 1000;
    Ms max_ejection_ms = 16000;
    int max_ejection_percent = 50;
};

struct LocalityConfig {
    std::string local_zone;
    double overprovisioning_factor = 1.4;
    double panic_threshold = 0.0;
    bool enable_panic_mode = true;
};

struct CallOutcome {
    bool success = true;
    double latency_ms = 1.0;
};

struct RouteDecision {
    bool ok = false;
    std::string endpoint_id;
    std::string zone;
    bool spilled_over = false;
    bool panic_mode = false;
};

}  // namespace archdesign
