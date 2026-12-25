#include "balancer.hpp"

#include <algorithm>
#include <set>

namespace archdesign {

LoadBalancer::LoadBalancer(LbPolicy policy, std::uint64_t seed) : policy_(policy), rng_(seed) {}

std::string LoadBalancer::pick(const std::vector<Endpoint>& candidates) {
    if (candidates.empty()) return "";
    switch (policy_) {
        case LbPolicy::PickFirst:
            return pick_first(candidates);
        case LbPolicy::RoundRobin:
            return pick_round_robin(candidates);
        case LbPolicy::SmoothWeightedRR:
            return pick_smooth_wrr(candidates);
        case LbPolicy::PowerOfTwoChoices:
            return pick_p2c(candidates);
    }
    return candidates.front().id;
}

void LoadBalancer::on_start(const std::string& endpoint_id) {
    ++p2c_stats_[endpoint_id].inflight;
}

void LoadBalancer::on_finish(const std::string& endpoint_id, double latency_ms) {
    P2cStats& s = p2c_stats_[endpoint_id];
    if (s.inflight > 0) --s.inflight;
    if (!s.initialized) {
        s.ewma_latency_ms = latency_ms;
        s.initialized = true;
    } else {
        s.ewma_latency_ms = 0.7 * s.ewma_latency_ms + 0.3 * latency_ms;
    }
}

int LoadBalancer::inflight(const std::string& endpoint_id) const {
    auto it = p2c_stats_.find(endpoint_id);
    return it == p2c_stats_.end() ? 0 : it->second.inflight;
}

double LoadBalancer::ewma_latency(const std::string& endpoint_id) const {
    auto it = p2c_stats_.find(endpoint_id);
    return it == p2c_stats_.end() ? 0.0 : it->second.ewma_latency_ms;
}

LbPolicy LoadBalancer::policy() const { return policy_; }

std::string LoadBalancer::pick_first(const std::vector<Endpoint>& candidates) {
    if (!sticky_id_.empty()) {
        for (const auto& ep : candidates) {
            if (ep.id == sticky_id_) return sticky_id_;
        }
    }
    sticky_id_ = candidates.front().id;
    return sticky_id_;
}

std::string LoadBalancer::pick_round_robin(const std::vector<Endpoint>& candidates) {
    const std::size_t idx = rr_cursor_ % candidates.size();
    ++rr_cursor_;
    return candidates[idx].id;
}

std::string LoadBalancer::pick_smooth_wrr(const std::vector<Endpoint>& candidates) {
    // 清理已下线节点的陈旧权重。
    std::set<std::string> present;
    for (const auto& ep : candidates) present.insert(ep.id);
    for (auto it = current_weights_.begin(); it != current_weights_.end();) {
        if (present.count(it->first) == 0) {
            it = current_weights_.erase(it);
        } else {
            ++it;
        }
    }

    int total_weight = 0;
    const Endpoint* best = &candidates.front();
    int best_weight = 0;
    bool first = true;

    for (const auto& ep : candidates) {
        const int eff = std::max(1, ep.weight);
        total_weight += eff;
        int& cur = current_weights_[ep.id];
        cur += eff;
        if (first || cur > best_weight) {
            first = false;
            best = &ep;
            best_weight = cur;
        }
    }

    current_weights_[best->id] -= total_weight;
    return best->id;
}

std::string LoadBalancer::pick_p2c(const std::vector<Endpoint>& candidates) {
    if (candidates.size() == 1) return candidates.front().id;
    const std::size_t n = candidates.size();
    const std::size_t i = static_cast<std::size_t>(rng_() % n);
    std::size_t j = static_cast<std::size_t>(rng_() % (n - 1));
    if (j >= i) ++j;

    const double si = load_score(candidates[i].id);
    const double sj = load_score(candidates[j].id);
    return (si <= sj) ? candidates[i].id : candidates[j].id;
}

double LoadBalancer::load_score(const std::string& endpoint_id) const {
    auto it = p2c_stats_.find(endpoint_id);
    if (it == p2c_stats_.end()) return 1.0;
    return static_cast<double>(it->second.inflight) * 100.0 + it->second.ewma_latency_ms;
}

}  // namespace archdesign
