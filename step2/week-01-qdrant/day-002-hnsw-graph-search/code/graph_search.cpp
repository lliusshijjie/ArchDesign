#include "graph_search.hpp"

#include <algorithm>
#include <queue>
#include <tuple>
#include <utility>

namespace {

Hit score(const Graph& graph, NodeId id, double query) {
    const double delta = graph.positions.at(id) - query;
    return {id, delta * delta};
}

bool ranks_before(const Hit& left, const Hit& right) {
    return std::tie(left.squared_distance, left.id) < std::tie(right.squared_distance, right.id);
}

struct ClosestFirst {
    bool operator()(const Hit& left, const Hit& right) const {
        return ranks_before(right, left);
    }
};

struct FarthestFirst {
    bool operator()(const Hit& left, const Hit& right) const {
        return ranks_before(left, right);
    }
};

using Frontier = std::priority_queue<Hit, std::vector<Hit>, ClosestFirst>;
using Nearest = std::priority_queue<Hit, std::vector<Hit>, FarthestFirst>;

template <typename Queue>
std::vector<Hit> drain(Queue queue) {
    std::vector<Hit> hits;
    hits.reserve(queue.size());
    while (!queue.empty()) {
        hits.push_back(queue.top());
        queue.pop();
    }
    return hits;
}

Hit descend(const Graph& graph, double query, SearchOptions options, SearchResult& result) {
    auto current = score(graph, graph.entry, query);
    result.seed_evaluations = 1;
    if (options.trace) {
        result.descent.push_back(current.id);
    }

    const auto levels = options.use_upper_layers ? graph.layers.size() : 1;
    for (auto level = levels; level > 1; --level) {
        bool changed;
        do {
            changed = false;
            const auto& neighbors = graph.layers.at(level - 1).at(current.id);
            for (const auto id : neighbors) {
                const auto candidate = score(graph, id, query);
                ++result.upper_evaluations;
                if (candidate.squared_distance < current.squared_distance) {
                    current = candidate;
                    changed = true;
                }
            }
            if (changed && options.trace) {
                result.descent.push_back(current.id);
            }
        } while (changed);
    }
    return current;
}

} // namespace

SearchResult search_graph(const Graph& graph, double query, SearchOptions options) {
    SearchResult result;
    if (options.k == 0 || graph.positions.empty()) {
        return result;
    }

    const auto width = std::max(options.k, options.ef);
    const auto base_entry = descend(graph, query, options, result);
    result.base_entry = base_entry.id;

    Frontier frontier;
    Nearest nearest;
    std::vector<bool> visited(graph.positions.size(), false);
    frontier.push(base_entry);
    nearest.push(base_entry);
    visited.at(base_entry.id) = true;

    while (!frontier.empty()) {
        const auto current = frontier.top();
        frontier.pop();
        if (nearest.size() == width && current.squared_distance > nearest.top().squared_distance) {
            result.cutoff_candidate = current.id;
            break;
        }

        Expansion step{current.id, {}, {}, {}};
        for (const auto id : graph.layers.at(0).at(current.id)) {
            if (visited.at(id)) {
                continue;
            }
            visited[id] = true;
            const auto candidate = score(graph, id, query);
            ++result.base_evaluations;
            if (options.trace) {
                step.scored.push_back(candidate);
            }

            if (nearest.size() < width || ranks_before(candidate, nearest.top())) {
                if (nearest.size() == width) {
                    nearest.pop();
                }
                nearest.push(candidate);
                frontier.push(candidate);
            }
        }
        if (options.trace) {
            step.frontier = drain(frontier);
            step.nearest = drain(nearest);
            std::ranges::reverse(step.nearest);
            result.expansions.push_back(std::move(step));
        }
    }

    result.hits = drain(std::move(nearest));
    std::ranges::reverse(result.hits);
    result.hits.resize(std::min(options.k, result.hits.size()));
    return result;
}
