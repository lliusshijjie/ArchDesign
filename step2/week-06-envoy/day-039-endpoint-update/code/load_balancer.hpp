#pragma once

#include "lb_types.hpp"

#include <cstddef>
#include <vector>

// 支持 Weighted Round-Robin 与 Least Request（按 active_requests / weight 选最小负载后端）。
class LoadBalancer {
public:
    explicit LoadBalancer(LbPolicy policy = LbPolicy::kWeightedRoundRobin);

    // 从可接新流量的健康端点（healthy && !draining && weight > 0）中挑选一个返回索引；无可用返回 -1。
    int pickEndpoint(const std::vector<EndpointInfo>& endpoints);

private:
    int pickWeightedRoundRobin(const std::vector<EndpointInfo>& endpoints);
    int pickLeastRequest(const std::vector<EndpointInfo>& endpoints);

    LbPolicy policy_;
    size_t rr_cursor_ = 0;
};
