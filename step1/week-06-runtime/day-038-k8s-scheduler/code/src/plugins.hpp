// plugins.hpp
//
// K8s 调度 Filter 与 Score 插件集合。

#pragma once

#include <map>
#include <string>

#include "common.hpp"

namespace archdesign {

struct FilterResult {
    bool ok = true;
    std::string reason;
};

struct ScorePluginConfig {
    double least_allocated_weight = 1.0;
    double most_allocated_weight = 0.0;
    double balanced_weight = 1.0;
    double zone_spread_weight = 1.0;
};

FilterResult filter_resources_fit(const Pod& pod, const Node& node);
FilterResult filter_node_selector(const Pod& pod, const Node& node);
FilterResult filter_taint_toleration(const Pod& pod, const Node& node);
FilterResult filter_anti_affinity(const Pod& pod, const Node& node,
                                  const std::map<std::string, Pod>& pods);

FilterResult run_static_filters(const Pod& pod, const Node& node);
FilterResult run_all_filters(const Pod& pod, const Node& node,
                             const std::map<std::string, Pod>& pods);

double score_least_allocated(const Pod& pod, const Node& node);
double score_most_allocated(const Pod& pod, const Node& node);
double score_balanced_allocation(const Pod& pod, const Node& node);
double score_zone_spread(const Pod& pod, const Node& node,
                         const std::map<std::string, Node>& nodes,
                         const std::map<std::string, Pod>& pods);
double score_node(const Pod& pod, const Node& node, const std::map<std::string, Node>& nodes,
                  const std::map<std::string, Pod>& pods, const ScorePluginConfig& cfg);

}  // namespace archdesign
