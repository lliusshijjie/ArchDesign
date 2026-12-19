#pragma once

#include "lb_types.hpp"
#include "load_balancer.hpp"

#include <cstdint>
#include <string>
#include <vector>

// 模拟 EDS 端点集合动态更新与优雅排空（Drain）：
// - 移除一个仍有在途请求的端点时，不立刻强杀断开，而是标记 draining=true（拒接新请求）
// - 等该端点 active_requests 归零后才真正物理摘除
class EndpointManager {
public:
    explicit EndpointManager(LbPolicy policy = LbPolicy::kWeightedRoundRobin);

    // 全量替换 EDS 目标端点列表（模拟收到新的 ClusterLoadAssignment）。
    void applyEdsSnapshot(const std::vector<EndpointInfo>& desired);

    RequestHandle startRequest();
    bool completeRequest(uint64_t request_id);

    bool hasEndpoint(const std::string& id) const;
    const EndpointInfo* findEndpoint(const std::string& id) const;
    size_t activeEndpointCount() const;
    size_t drainingEndpointCount() const;
    size_t totalEndpointRecords() const { return endpoints_.size(); }
    uint64_t completedRequests() const { return completed_requests_; }

private:
    void reapDrainedEndpoints();

    LoadBalancer lb_;
    std::vector<EndpointInfo> endpoints_;
    std::vector<RequestHandle> in_flight_;
    uint64_t next_req_id_ = 1;
    uint64_t completed_requests_ = 0;
};
