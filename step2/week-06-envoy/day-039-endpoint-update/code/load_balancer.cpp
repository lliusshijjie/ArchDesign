#include "load_balancer.hpp"

#include <limits>

LoadBalancer::LoadBalancer(LbPolicy policy) : policy_(policy) {}

int LoadBalancer::pickEndpoint(const std::vector<EndpointInfo>& endpoints)
{
    if (policy_ == LbPolicy::kLeastRequest) {
        return pickLeastRequest(endpoints);
    }
    return pickWeightedRoundRobin(endpoints);
}

int LoadBalancer::pickWeightedRoundRobin(const std::vector<EndpointInfo>& endpoints)
{
    std::vector<int> expanded;
    for (size_t i = 0; i < endpoints.size(); ++i) {
        const auto& ep = endpoints[i];
        if (ep.healthy && !ep.draining && ep.weight > 0) {
            for (uint32_t w = 0; w < ep.weight; ++w) {
                expanded.push_back(static_cast<int>(i));
            }
        }
    }
    if (expanded.empty()) {
        return -1;
    }
    const int chosen = expanded[rr_cursor_ % expanded.size()];
    rr_cursor_ = (rr_cursor_ + 1) % expanded.size();
    return chosen;
}

int LoadBalancer::pickLeastRequest(const std::vector<EndpointInfo>& endpoints)
{
    int best_idx = -1;
    double best_score = std::numeric_limits<double>::max();
    uint64_t best_total = std::numeric_limits<uint64_t>::max();

    for (size_t i = 0; i < endpoints.size(); ++i) {
        const auto& ep = endpoints[i];
        if (!ep.healthy || ep.draining || ep.weight == 0) {
            continue;
        }
        const double score = static_cast<double>(ep.active_requests) / static_cast<double>(ep.weight);
        if (score < best_score || (score == best_score && ep.total_assigned < best_total)) {
            best_score = score;
            best_total = ep.total_assigned;
            best_idx = static_cast<int>(i);
        }
    }
    return best_idx;
}
