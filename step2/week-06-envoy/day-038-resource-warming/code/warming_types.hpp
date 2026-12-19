#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct WarmingListener {
    std::string name;
    std::string version;
    std::string required_rds_name;
    int64_t warming_deadline_ms = 0;
};

struct WarmingCluster {
    std::string name;
    std::string version;
    std::string required_eds_name;
    int64_t warming_deadline_ms = 0;
};

struct WarmingRouteConfig {
    std::string name;
    std::string version;
    std::string target_cluster;
};

struct WarmingEndpoints {
    std::string eds_name;
    std::string version;
    std::vector<std::string> addresses;
};

enum class ResourcePhase {
    kMissing,
    kWarming,
    kActive
};

struct WarmingStats {
    uint64_t listener_promotions = 0;
    uint64_t cluster_promotions = 0;
    uint64_t warming_timeouts = 0;
};
