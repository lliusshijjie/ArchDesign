#include "search_lab.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace review {
namespace {

void keep_best(std::optional<Hit>& best, const Hit& candidate) {
    if (!best || std::tie(candidate.squared_distance, candidate.id) <
                     std::tie(best->squared_distance, best->id)) {
        best = candidate;
    }
}

Route choose_route(const Segment& segment, Plan plan, Bounds bounds, std::size_t scan_threshold) {
    if (plan == Plan::exact || segment.graph.layers.empty()) {
        return Route::scan;
    }
    if (plan == Plan::force_graph) {
        return Route::graph;
    }
    // On the toy fixture the bounds lie on one side of the threshold.
    // Use a scan as the fallback in this lab when the bounds overlap it.
    return route_from_bounds(bounds, scan_threshold) == Route::graph ? Route::graph : Route::scan;
}

void scan_segment(const Segment& segment, const std::vector<NodeId>& eligible, double query,
                  SegmentResult& result) {
    for (const auto id : eligible) {
        const auto global_id = segment.first_id + id;
        const auto delta = segment.graph.positions.at(id) - query;
        keep_best(result.best, {global_id, delta * delta});
        result.scored.push_back(global_id);
    }
}

void search_filtered_graph(const Segment& segment, const std::vector<NodeId>& eligible,
                           const Query& query, SegmentResult& result) {
    if (eligible.empty()) {
        return;
    }
    Graph filtered = segment.graph;
    std::vector<bool> allowed(filtered.positions.size(), false);
    for (const auto id : eligible) {
        allowed.at(id) = true;
    }
    if (!allowed.at(filtered.entry)) {
        filtered.entry = *std::ranges::min_element(eligible);
    }
    for (auto& neighbors : filtered.layers.front()) {
        std::erase_if(neighbors, [&](NodeId id) { return !allowed.at(id); });
    }

    const auto graph_result = search_graph(filtered, query.position, {1, query.ef, false, true});
    result.scored.push_back(segment.first_id + graph_result.base_entry.value());
    for (const auto& expansion : graph_result.expansions) {
        result.expanded.push_back(segment.first_id + expansion.expanded);
        for (const auto& hit : expansion.scored) {
            result.scored.push_back(segment.first_id + hit.id);
        }
    }
    if (!graph_result.hits.empty()) {
        const auto& hit = graph_result.hits.front();
        result.best = Hit{segment.first_id + hit.id, hit.squared_distance};
    }
}

} // namespace

Segment::Segment(std::string_view segment_name, NodeId first_global_id, Graph index_graph,
                 std::vector<Payload> payloads)
    : name(segment_name), first_id(first_global_id), graph(std::move(index_graph)),
      payload_index(payloads) {
    if (graph.positions.size() != payloads.size() || graph.layers.size() > 1) {
        throw std::invalid_argument("a lab segment needs one payload per vector and at most one graph layer");
    }
}

QueryResult search(const std::vector<Segment>& segments, const Query& query,
                   std::size_t scan_threshold) {
    QueryResult result;
    for (const auto& segment : segments) {
        const auto eligible = segment.payload_index.matching(query.filter);
        const auto bounds = segment.payload_index.estimate(query.filter);
        const auto route = choose_route(segment, query.plan, bounds, scan_threshold);
        SegmentResult local{segment.name, bounds, route, {}, {}, {}, {}};
        for (const auto id : eligible) {
            local.eligible.push_back(segment.first_id + id);
        }
        std::ranges::sort(local.eligible);

        if (route == Route::graph) {
            search_filtered_graph(segment, eligible, query, local);
        } else {
            scan_segment(segment, eligible, query.position, local);
        }
        if (local.best) {
            keep_best(result.best, *local.best);
        }
        result.segments.push_back(std::move(local));
    }
    return result;
}

} // namespace review
