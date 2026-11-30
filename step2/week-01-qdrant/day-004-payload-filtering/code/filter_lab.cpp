#include "filter_lab.hpp"

#include "payload_index.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <numeric>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t top = 2;
constexpr std::size_t threshold = 3;
constexpr double query = 0.0;
constexpr Filter all_a{'A', 1, 5};
constexpr std::array payloads{
    Payload{'A', 1}, Payload{'B', 1}, Payload{'A', 2}, Payload{'B', 2},
    Payload{'B', 3}, Payload{'A', 3}, Payload{'B', 4}, Payload{'A', 4},
};
constexpr std::array<double, payloads.size()> positions{8, 7, 0, 1, 2, 10, 3, 4};

struct Ranked {
    std::vector<Hit> hits;
    std::size_t vector_scores;
};

void connect(Layer& links, NodeId left, NodeId right) {
    links[left].push_back(right);
    links[right].push_back(left);
}

Graph base_graph() {
    Graph graph{{positions.begin(), positions.end()}, {Layer(positions.size())}, 0};
    for (NodeId id = 1; id < positions.size(); ++id) {
        connect(graph.layers[0], id - 1, id);
    }
    return graph;
}

Ranked scan(std::span<const NodeId> ids) {
    Ranked ranked{{}, ids.size()};
    ranked.hits.reserve(ids.size());
    for (const auto id : ids) {
        const double delta = positions[id] - query;
        ranked.hits.push_back({id, delta * delta});
    }
    std::ranges::sort(ranked.hits, {}, [](const Hit& hit) {
        return std::tie(hit.squared_distance, hit.id);
    });
    ranked.hits.resize(std::min(top, ranked.hits.size()));
    return ranked;
}

Ranked filtered_graph_search(const Graph& graph, std::span<const NodeId> ids) {
    if (ids.empty()) {
        return {{}, 0};
    }
    std::vector<bool> allowed(positions.size(), false);
    for (const auto id : ids) {
        allowed[id] = true;
    }

    // Materialize the induced layer for the lab. Qdrant checks the filter while traversing.
    Graph filtered{graph.positions, {Layer(graph.positions.size())}, ids.front()};
    for (const auto id : ids) {
        for (const auto neighbor : graph.layers[0][id]) {
            if (allowed[neighbor]) {
                filtered.layers[0][id].push_back(neighbor);
            }
        }
    }

    auto result = search_graph(filtered, query, {top, positions.size()});
    return {std::move(result.hits), result.seed_evaluations + result.base_evaluations};
}

std::vector<NodeId> ranked_ids(const Ranked& ranked) {
    std::vector<NodeId> ids;
    for (const auto& hit : ranked.hits) {
        ids.push_back(hit.id);
    }
    return ids;
}

void print_ids(std::span<const NodeId> ids) {
    std::cout << '[';
    bool first = true;
    for (const auto id : ids) {
        if (!first) {
            std::cout << ' ';
        }
        std::cout << id;
        first = false;
    }
    std::cout << ']';
}

void print_ranked(std::string_view label, const Ranked& ranked) {
    std::cout << label << " ids=";
    print_ids(ranked_ids(ranked));
    std::cout << " vector_scores=" << ranked.vector_scores << '\n';
}

bool routing(const PayloadIndex& index) {
    struct Example {
        Filter filter;
        Bounds expected_bounds;
        Route expected_route;
        std::string_view label;
        std::vector<NodeId> expected_ids;
    };

    const std::array examples{
        Example{{'A', 2, 3}, {0, 2}, Route::scan, "scan", {2}},
        Example{{'A', 1, 4}, {2, 4}, Route::sample, "sample", {0, 2, 5}},
        Example{all_a, {4, 4}, Route::graph, "graph", {0, 2, 5, 7}},
        Example{{'Z', 1, 5}, {0, 0}, Route::scan, "scan", {}},
    };

    for (const auto& example : examples) {
        const auto bounds = index.estimate(example.filter);
        const auto route = route_from_bounds(bounds, threshold);
        const auto ids = index.matching(example.filter);
        if (bounds != example.expected_bounds || route != example.expected_route || ids != example.expected_ids) {
            return false;
        }
        std::cout << example.filter.tenant << " days=[" << example.filter.first_day << ','
                  << example.filter.end_day << ") bounds=[" << bounds.min << ',' << bounds.max
                  << "] route=" << example.label << " actual=";
        print_ids(ids);
        std::cout << '\n';
    }

    const auto narrow = scan(index.matching({'A', 2, 3}));
    print_ranked("indexed narrow scan", narrow);
    return narrow.vector_scores == 1 && ranked_ids(narrow) == std::vector<NodeId>{2} &&
           route_from_bounds({0, threshold}, threshold) == Route::sample &&
           route_from_bounds({threshold, 4}, threshold) == Route::sample;
}

bool post_filter(const PayloadIndex& index) {
    const auto eligible = index.matching(all_a);
    const auto exact = scan(eligible);
    std::array<NodeId, positions.size()> all{};
    std::iota(all.begin(), all.end(), NodeId{0});
    auto truncated = scan(all);
    print_ranked("exact filtered reference", exact);
    print_ranked("global top 2", truncated);
    std::erase_if(truncated.hits, [&](const Hit& hit) {
        return std::ranges::find(eligible, hit.id) == eligible.end();
    });
    print_ranked("filter after global top 2", truncated);
    return exact.vector_scores == 4 && ranked_ids(exact) == std::vector<NodeId>{2, 7} &&
           truncated.vector_scores == 8 && ranked_ids(truncated) == std::vector<NodeId>{2};
}

bool connectivity(const PayloadIndex& index) {
    const auto eligible = index.matching(all_a);
    auto graph = base_graph();
    const auto disconnected = filtered_graph_search(graph, eligible);
    for (std::size_t i = 1; i < eligible.size(); ++i) {
        connect(graph.layers[0], eligible[i - 1], eligible[i]);
    }
    const auto enriched = filtered_graph_search(graph, eligible);
    const auto exact = scan(eligible);
    print_ranked("induced graph", disconnected);
    print_ranked("with payload edges", enriched);
    print_ranked("exact filtered reference", exact);
    return disconnected.vector_scores == 1 && ranked_ids(disconnected) == std::vector<NodeId>{0} &&
           enriched.vector_scores == 4 && ranked_ids(enriched) == ranked_ids(exact) &&
           ranked_ids(exact) == std::vector<NodeId>{2, 7};
}

} // namespace

bool run_filter_scenario(std::string_view name) {
    const PayloadIndex index(payloads);
    if (name == "routing") {
        return routing(index);
    }
    if (name == "post-filter") {
        return post_filter(index);
    }
    if (name == "connectivity") {
        return connectivity(index);
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
