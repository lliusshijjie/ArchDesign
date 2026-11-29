#pragma once

#include <cstddef>
#include <optional>
#include <vector>

using NodeId = std::size_t;
using Layer = std::vector<std::vector<NodeId>>;

struct Graph {
    std::vector<double> positions;
    std::vector<Layer> layers;
    NodeId entry = 0;
};

struct Hit {
    NodeId id;
    double squared_distance;
};

struct SearchOptions {
    std::size_t k;
    std::size_t ef;
    bool use_upper_layers = true;
    bool trace = false;
};

struct Expansion {
    NodeId expanded;
    std::vector<Hit> scored;
    std::vector<Hit> frontier;
    std::vector<Hit> nearest;
};

struct SearchResult {
    std::vector<Hit> hits;
    std::optional<NodeId> base_entry;
    std::optional<NodeId> cutoff_candidate;
    std::size_t seed_evaluations = 0;
    std::size_t upper_evaluations = 0;
    std::size_t base_evaluations = 0;
    std::vector<NodeId> descent;
    std::vector<Expansion> expansions;
};

SearchResult search_graph(const Graph& graph, double query, SearchOptions options);
