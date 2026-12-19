#pragma once

#include <cstdint>
#include <string>

enum class LbPolicy {
    kWeightedRoundRobin,
    kLeastRequest
};

struct EndpointInfo {
    std::string id;
    uint32_t weight = 1;
    bool healthy = true;
    bool draining = false;
    uint32_t active_requests = 0;
    uint64_t total_assigned = 0;
    uint64_t total_completed = 0;
};

struct RequestHandle {
    uint64_t request_id = 0;
    std::string endpoint_id;
    bool ok = false;
};
