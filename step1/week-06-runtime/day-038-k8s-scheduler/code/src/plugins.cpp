#include "plugins.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

namespace {

double ratio(std::int64_t used, std::int64_t cap) {
    if (cap <= 0) return 1.0;
    return std::clamp(static_cast<double>(used) / static_cast<double>(cap), 0.0, 1.0);
}

bool tolerates(const std::vector<Toleration>& tolerations, const Taint& taint) {
    for (const auto& tol : tolerations) {
        if (tol.key != taint.key) continue;
        if (tol.match_any_value || tol.value == taint.value) return true;
    }
    return false;
}

}  // namespace

FilterResult filter_resources_fit(const Pod& pod, const Node& node) {
    if (!node.free_resources().fits(pod.requests)) {
        return {false, "insufficient resources"};
    }
    return {true, ""};
}

FilterResult filter_node_selector(const Pod& pod, const Node& node) {
    for (const auto& [k, v] : pod.node_selector) {
        auto it = node.labels.find(k);
        if (it == node.labels.end() || it->second != v) {
            return {false, "nodeSelector mismatch: " + k};
        }
    }
    return {true, ""};
}

FilterResult filter_taint_toleration(const Pod& pod, const Node& node) {
    for (const auto& taint : node.taints) {
        if (taint.effect == TaintEffect::NoSchedule && !tolerates(pod.tolerations, taint)) {
            return {false, "untolerated taint: " + taint.key};
        }
    }
    return {true, ""};
}

FilterResult filter_anti_affinity(const Pod& pod, const Node& node,
                                  const std::map<std::string, Pod>& pods) {
    if (pod.anti_affinity_app.empty()) return {true, ""};
    for (const std::string& existing_id : node.pods) {
        auto it = pods.find(existing_id);
        if (it != pods.end() && it->second.app_label == pod.anti_affinity_app) {
            return {false, "podAntiAffinity conflict: " + pod.anti_affinity_app};
        }
    }
    return {true, ""};
}

FilterResult run_static_filters(const Pod& pod, const Node& node) {
    if (auto r = filter_node_selector(pod, node); !r.ok) return r;
    if (auto r = filter_taint_toleration(pod, node); !r.ok) return r;
    return {true, ""};
}

FilterResult run_all_filters(const Pod& pod, const Node& node,
                             const std::map<std::string, Pod>& pods) {
    if (auto r = run_static_filters(pod, node); !r.ok) return r;
    if (auto r = filter_resources_fit(pod, node); !r.ok) return r;
    if (auto r = filter_anti_affinity(pod, node, pods); !r.ok) return r;
    return {true, ""};
}

double score_least_allocated(const Pod& pod, const Node& node) {
    const double cpu_frac = ratio(node.used.cpu_milli + pod.requests.cpu_milli,
                                  node.allocatable.cpu_milli);
    const double mem_frac = ratio(node.used.memory_mb + pod.requests.memory_mb,
                                  node.allocatable.memory_mb);
    return 100.0 * ((1.0 - cpu_frac) + (1.0 - mem_frac)) * 0.5;
}

double score_most_allocated(const Pod& pod, const Node& node) {
    return 100.0 - score_least_allocated(pod, node);
}

double score_balanced_allocation(const Pod& pod, const Node& node) {
    const double cpu_frac = ratio(node.used.cpu_milli + pod.requests.cpu_milli,
                                  node.allocatable.cpu_milli);
    const double mem_frac = ratio(node.used.memory_mb + pod.requests.memory_mb,
                                  node.allocatable.memory_mb);
    return 100.0 * (1.0 - std::abs(cpu_frac - mem_frac));
}

double score_zone_spread(const Pod& pod, const Node& node,
                         const std::map<std::string, Node>& nodes,
                         const std::map<std::string, Pod>& pods) {
    if (pod.app_label.empty()) return 100.0;
    int same_in_zone = 0;
    for (const auto& [nid, n] : nodes) {
        if (n.zone != node.zone) continue;
        for (const std::string& pid : n.pods) {
            auto it = pods.find(pid);
            if (it != pods.end() && it->second.app_label == pod.app_label) {
                ++same_in_zone;
            }
        }
    }
    return 100.0 / (1.0 + static_cast<double>(same_in_zone));
}

double score_node(const Pod& pod, const Node& node, const std::map<std::string, Node>& nodes,
                  const std::map<std::string, Pod>& pods, const ScorePluginConfig& cfg) {
    double weight_sum = 0.0;
    double total = 0.0;
    if (cfg.least_allocated_weight > 0.0) {
        total += cfg.least_allocated_weight * score_least_allocated(pod, node);
        weight_sum += cfg.least_allocated_weight;
    }
    if (cfg.most_allocated_weight > 0.0) {
        total += cfg.most_allocated_weight * score_most_allocated(pod, node);
        weight_sum += cfg.most_allocated_weight;
    }
    if (cfg.balanced_weight > 0.0) {
        total += cfg.balanced_weight * score_balanced_allocation(pod, node);
        weight_sum += cfg.balanced_weight;
    }
    if (cfg.zone_spread_weight > 0.0) {
        total += cfg.zone_spread_weight * score_zone_spread(pod, node, nodes, pods);
        weight_sum += cfg.zone_spread_weight;
    }
    return weight_sum > 0.0 ? (total / weight_sum) : 0.0;
}

}  // namespace archdesign
