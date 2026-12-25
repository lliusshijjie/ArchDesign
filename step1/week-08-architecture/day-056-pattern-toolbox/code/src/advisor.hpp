// advisor.hpp
//
// Day 56 架构决策顾问：根据系统约束生成拓扑有序蓝图与权衡/反模式告警。

#pragma once

#include "catalog.hpp"
#include "graph.hpp"

namespace archdesign {

class ArchitectureAdvisor {
public:
    ArchitectureAdvisor(const PatternCatalog& catalog, const PatternGraph& graph);

    RecommendationReport recommend(const SystemConstraints& constraints) const;

private:
    const PatternCatalog& catalog_;
    const PatternGraph& graph_;
};

}  // namespace archdesign
