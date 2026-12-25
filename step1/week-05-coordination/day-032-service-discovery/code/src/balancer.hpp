// balancer.hpp
//
// 客户端负载均衡器：PickFirst、RoundRobin、SmoothWeightedRR、PowerOfTwoChoices。

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class LoadBalancer {
public:
    explicit LoadBalancer(LbPolicy policy = LbPolicy::RoundRobin, std::uint64_t seed = 42);

    std::string pick(const std::vector<Endpoint>& candidates);
    void on_start(const std::string& endpoint_id);
    void on_finish(const std::string& endpoint_id, double latency_ms);

    int inflight(const std::string& endpoint_id) const;
    double ewma_latency(const std::string& endpoint_id) const;
    LbPolicy policy() const;

private:
    struct P2cStats {
        int inflight = 0;
        double ewma_latency_ms = 1.0;
        bool initialized = false;
    };

    std::string pick_first(const std::vector<Endpoint>& candidates);
    std::string pick_round_robin(const std::vector<Endpoint>& candidates);
    std::string pick_smooth_wrr(const std::vector<Endpoint>& candidates);
    std::string pick_p2c(const std::vector<Endpoint>& candidates);
    double load_score(const std::string& endpoint_id) const;

    LbPolicy policy_;
    std::string sticky_id_;
    std::size_t rr_cursor_ = 0;
    std::map<std::string, int> current_weights_;
    std::map<std::string, P2cStats> p2c_stats_;
    std::mt19937_64 rng_;
};

}  // namespace archdesign
