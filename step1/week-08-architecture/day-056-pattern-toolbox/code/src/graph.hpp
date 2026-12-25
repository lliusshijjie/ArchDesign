// graph.hpp
//
// Day 56 模式依赖有向无环图（DAG）：环检测、传递依赖收集与 Kahn 拓扑排序。

#pragma once

#include <string>
#include <vector>

#include "catalog.hpp"

namespace archdesign {

class PatternGraph {
public:
    explicit PatternGraph(const PatternCatalog& catalog);

    bool has_valid_edges() const;
    bool is_acyclic() const;
    std::vector<std::string> prerequisites_of(const std::string& id) const;
    std::vector<std::string> topological_order(const std::vector<std::string>& subset_ids) const;

private:
    const PatternCatalog& catalog_;
};

}  // namespace archdesign
