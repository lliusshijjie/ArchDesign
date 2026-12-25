// graph.cpp
//
// Day 56 模式依赖图实现。

#include "graph.hpp"

#include <algorithm>
#include <map>
#include <queue>
#include <set>

namespace archdesign {

PatternGraph::PatternGraph(const PatternCatalog& catalog) : catalog_(catalog) {}

bool PatternGraph::has_valid_edges() const {
    for (const auto& card : catalog_.all()) {
        for (const auto& dep : card.depends_on) {
            if (catalog_.find(dep) == nullptr) {
                return false;
            }
        }
    }
    return true;
}

bool PatternGraph::is_acyclic() const {
    std::vector<std::string> all_ids;
    all_ids.reserve(catalog_.size());
    for (const auto& c : catalog_.all()) {
        all_ids.push_back(c.id);
    }
    return topological_order(all_ids).size() == all_ids.size();
}

std::vector<std::string> PatternGraph::prerequisites_of(const std::string& id) const {
    std::set<std::string> visited;
    std::queue<std::string> q;
    const auto* start = catalog_.find(id);
    if (!start) {
        return {};
    }
    for (const auto& dep : start->depends_on) {
        if (visited.insert(dep).second) {
            q.push(dep);
        }
    }
    while (!q.empty()) {
        const std::string cur = q.front();
        q.pop();
        if (const auto* card = catalog_.find(cur)) {
            for (const auto& dep : card->depends_on) {
                if (visited.insert(dep).second) {
                    q.push(dep);
                }
            }
        }
    }
    return std::vector<std::string>(visited.begin(), visited.end());
}

std::vector<std::string> PatternGraph::topological_order(
    const std::vector<std::string>& subset_ids) const {
    // 扩展包含所有传递前置依赖
    std::set<std::string> closure;
    std::queue<std::string> expand;
    for (const auto& id : subset_ids) {
        if (catalog_.find(id) != nullptr && closure.insert(id).second) {
            expand.push(id);
        }
    }
    while (!expand.empty()) {
        const std::string cur = expand.front();
        expand.pop();
        if (const auto* card = catalog_.find(cur)) {
            for (const auto& dep : card->depends_on) {
                if (catalog_.find(dep) != nullptr && closure.insert(dep).second) {
                    expand.push(dep);
                }
            }
        }
    }

    std::map<std::string, int> indegree;
    std::map<std::string, std::vector<std::string>> dependents;
    for (const auto& id : closure) {
        indegree[id] = 0;
    }
    for (const auto& id : closure) {
        const auto* card = catalog_.find(id);
        for (const auto& dep : card->depends_on) {
            if (closure.count(dep) > 0) {
                dependents[dep].push_back(id);
                ++indegree[id];
            }
        }
    }

    std::priority_queue<std::string, std::vector<std::string>, std::greater<std::string>> ready;
    for (const auto& [id, deg] : indegree) {
        if (deg == 0) {
            ready.push(id);
        }
    }

    std::vector<std::string> order;
    order.reserve(closure.size());
    while (!ready.empty()) {
        const std::string cur = ready.top();
        ready.pop();
        order.push_back(cur);
        for (const auto& next : dependents[cur]) {
            if (--indegree[next] == 0) {
                ready.push(next);
            }
        }
    }
    return order;
}

}  // namespace archdesign
