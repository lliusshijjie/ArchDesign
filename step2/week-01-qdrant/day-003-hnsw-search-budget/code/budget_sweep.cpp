#include "budget_sweep.hpp"

#include "graph_search.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t queries_per_group = 6;
constexpr std::array group_start{1, 20, 34};
constexpr std::array<std::size_t, 7> requested_widths{1, 3, 8, 10, 12, 16, 24};

struct ReferenceQuery {
    double position;
    std::array<NodeId, result_count> exact_ids;
};

struct Observation {
    std::size_t matches;
    std::size_t scores;
};

Graph make_graph() {
    Graph graph{
        {0, 1, 2, 3, 4, 5, 6, 7, 46, 47,
         19, 20, 21, 22, 23, 24, 25, 26, 55, 56,
         33, 34, 35, 36, 37, 38, 39, 40},
        {},
        0,
    };
    auto& links = graph.layers.emplace_back(graph.positions.size());
    for (NodeId id = 1; id < graph.positions.size(); ++id) {
        links[id - 1].push_back(id);
        links[id].push_back(id - 1);
    }
    return graph;
}

ReferenceQuery make_reference(const Graph& graph, double position) {
    std::vector<std::pair<double, NodeId>> scored;
    scored.reserve(graph.positions.size());
    for (NodeId id = 0; id < graph.positions.size(); ++id) {
        const double delta = graph.positions[id] - position;
        scored.emplace_back(delta * delta, id);
    }
    std::ranges::sort(scored);

    ReferenceQuery query{position, {}};
    for (std::size_t rank = 0; rank < result_count; ++rank) {
        query.exact_ids[rank] = scored[rank].second;
    }
    return query;
}

Summary summarize(std::span<const Observation> observations) {
    Summary result{observations.size(), 0, 0, 0};
    std::vector<std::size_t> scores;
    scores.reserve(observations.size());
    for (const auto& item : observations) {
        result.matched += item.matches;
        result.total_scores += item.scores;
        scores.push_back(item.scores);
    }
    std::ranges::sort(scores);
    // Nearest-rank p95, zero based: ceil(0.95 * n) - 1.
    result.p95_scores = scores[scores.size() - scores.size() / 20 - 1];
    return result;
}

Observation run_query(const Graph& graph, const ReferenceQuery& query, std::size_t ef) {
    const auto result = search_graph(graph, query.position, {result_count, ef});
    const auto matches = std::ranges::count_if(query.exact_ids, [&](NodeId id) {
        return std::ranges::any_of(result.hits, [id](const Hit& hit) { return hit.id == id; });
    });
    return {static_cast<std::size_t>(matches),
            result.seed_evaluations + result.upper_evaluations + result.base_evaluations};
}

} // namespace

double Summary::recall() const {
    return static_cast<double>(matched) / static_cast<double>(queries * result_count);
}

double Summary::mean_scores() const {
    return static_cast<double>(total_scores) / static_cast<double>(queries);
}

Sweep run_sweep() {
    const auto graph = make_graph();
    std::vector<ReferenceQuery> references;
    references.reserve(group_start.size() * queries_per_group);
    for (const auto first : group_start) {
        for (std::size_t offset = 0; offset < queries_per_group; ++offset) {
            references.push_back(make_reference(graph, first + static_cast<double>(offset)));
        }
    }

    Sweep sweep{graph.positions.size(), {}};
    for (const auto ef : requested_widths) {
        std::vector<Observation> observations;
        observations.reserve(references.size());
        for (const auto& query : references) {
            observations.push_back(run_query(graph, query, ef));
        }

        BudgetRow row{ef, std::max(ef, result_count), summarize(observations), {}};
        for (std::size_t group = 0; group < row.by_group.size(); ++group) {
            const auto batch = std::span{observations}.subspan(group * queries_per_group, queries_per_group);
            row.by_group[group] = summarize(batch);
        }
        sweep.rows.push_back(row);
    }
    return sweep;
}
