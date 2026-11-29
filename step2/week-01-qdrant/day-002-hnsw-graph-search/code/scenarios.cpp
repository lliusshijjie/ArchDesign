#include "scenarios.hpp"

#include "graph_search.hpp"

#include <algorithm>
#include <iostream>
#include <utility>

namespace {

constexpr double query = 0.0;

void connect(Layer& links, NodeId left, NodeId right) {
    links.at(left).push_back(right);
    links.at(right).push_back(left);
}

NodeId exact_nearest(const Graph& graph) {
    const auto rank = [&](NodeId id) {
        const auto delta = graph.positions.at(id) - query;
        return std::pair(delta * delta, id);
    };

    auto best = rank(0);
    for (NodeId id = 1; id < graph.positions.size(); ++id) {
        best = std::min(best, rank(id));
    }
    return best.second;
}

bool matches(const SearchResult& result, NodeId truth) {
    return result.hits.size() == 1 && result.hits.front().id == truth;
}

void print_hits(std::string_view label, const std::vector<Hit>& hits) {
    std::cout << ' ' << label << "=[";
    for (auto index = std::size_t{0}; index < hits.size(); ++index) {
        if (index != 0) {
            std::cout << ' ';
        }
        std::cout << hits[index].id << ':' << hits[index].squared_distance;
    }
    std::cout << ']';
}

void print_search(std::string_view label, const SearchResult& result, NodeId truth) {
    std::cout << label << " exact=" << truth << " base_entry=" << result.base_entry.value();
    print_hits("top", result.hits);
    std::cout << " recall@1=" << matches(result, truth)
              << " evaluations(seed/upper/L0)=" << result.seed_evaluations << '/'
              << result.upper_evaluations << '/' << result.base_evaluations
              << "\n  descent:";
    for (const auto id : result.descent) {
        std::cout << ' ' << id;
    }
    std::cout << '\n';

    for (const auto& step : result.expansions) {
        std::cout << "  expand=" << step.expanded;
        print_hits("scored", step.scored);
        print_hits("frontier", step.frontier);
        print_hits("nearest", step.nearest);
        std::cout << '\n';
    }
    if (result.cutoff_candidate) {
        std::cout << "  cutoff=" << *result.cutoff_candidate << '\n';
    }
}

bool layers() {
    constexpr NodeId node_count = 16;
    Graph graph{{}, {Layer(node_count), Layer(node_count)}, node_count - 1};
    auto& base = graph.layers[0];
    auto& upper = graph.layers[1];
    for (NodeId id = 0; id < node_count; ++id) {
        graph.positions.push_back(static_cast<double>(id));
        if (id != 0) {
            connect(base, id - 1, id);
        }
    }
    connect(upper, 15, 9);
    connect(upper, 9, 3);
    connect(upper, 3, 0);

    const auto truth = exact_nearest(graph);
    const auto flat = search_graph(graph, query, {1, 1, false, true});
    const auto layered = search_graph(graph, query, {1, 1, true, true});
    print_search("flat", flat, truth);
    print_search("layered", layered, truth);
    return truth == 0 && matches(flat, truth) && matches(layered, truth) && flat.base_entry == 15 &&
           flat.upper_evaluations == 0 && flat.base_evaluations == 15 && layered.base_entry == 0 &&
           layered.descent == std::vector<NodeId>{15, 9, 3, 0} && layered.upper_evaluations == 6 &&
           layered.base_evaluations == 1;
}

bool detour() {
    Graph graph{{4.0, 6.0, 1.0}, {Layer(3)}, 0};
    connect(graph.layers[0], 0, 1);
    connect(graph.layers[0], 1, 2);

    const auto truth = exact_nearest(graph);
    const auto narrow = search_graph(graph, query, {1, 1, true, true});
    const auto wide = search_graph(graph, query, {1, 2, true, true});
    print_search("ef=1", narrow, truth);
    print_search("ef=2", wide, truth);
    return truth == 2 && matches(narrow, 0) && narrow.base_evaluations == 1 && matches(wide, truth) &&
           wide.base_evaluations == 2 && wide.expansions.size() == 3 && wide.expansions[1].expanded == 1;
}

bool disconnected() {
    Graph graph{{4.0, 6.0, 1.0}, {Layer(3)}, 0};
    connect(graph.layers[0], 0, 1);

    const auto truth = exact_nearest(graph);
    const auto result = search_graph(graph, query, {1, 8, true, true});
    print_search("missing bridge, ef=8", result, truth);
    return truth == 2 && matches(result, 0) && result.base_evaluations == 1 && result.expansions.size() == 2;
}

bool cutoff() {
    Graph graph{{4.0, 5.0, 2.0, 1.0}, {Layer(4)}, 0};
    connect(graph.layers[0], 0, 1);
    connect(graph.layers[0], 0, 2);
    connect(graph.layers[0], 2, 3);

    const auto truth = exact_nearest(graph);
    const auto result = search_graph(graph, query, {1, 2, true, true});
    print_search("cutoff, ef=2", result, truth);
    return truth == 3 && matches(result, truth) && result.cutoff_candidate == 1 &&
           std::ranges::none_of(result.expansions, [](const Expansion& step) { return step.expanded == 1; });
}

bool limits() {
    Graph graph{{2.0, -1.0, 1.0}, {Layer(3)}, 0};
    connect(graph.layers[0], 0, 2);
    connect(graph.layers[0], 0, 1);

    const auto result = search_graph(graph, query, {2, 1, true, false});
    const auto no_results = search_graph(graph, query, {0, 8, true, false});
    const auto empty_graph = search_graph({}, query, {1, 8, true, false});
    return result.hits.size() == 2 && result.hits[0].id == 1 && result.hits[1].id == 2 &&
           no_results.hits.empty() && no_results.seed_evaluations == 0 && empty_graph.hits.empty();
}

} // namespace

bool run_scenario(std::string_view name) {
    if (name == "layers") {
        return layers();
    }
    if (name == "detour") {
        return detour();
    }
    if (name == "disconnected") {
        return disconnected();
    }
    if (name == "cutoff") {
        return cutoff();
    }
    if (name == "limits") {
        return limits();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
