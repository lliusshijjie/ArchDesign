#pragma once

#include "payload_index.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace review {

enum class Plan { adaptive, exact, force_graph };

struct Query {
    double position;
    Filter filter;
    std::size_t ef;
    Plan plan = Plan::adaptive;
};

struct Segment {
    Segment(std::string_view segment_name, NodeId first_global_id, Graph index_graph,
            std::vector<Payload> payloads);

    std::string_view name;
    NodeId first_id;
    Graph graph;
    PayloadIndex payload_index;
};

struct SegmentResult {
    std::string_view name;
    Bounds bounds;
    Route route;
    std::vector<NodeId> eligible;
    std::vector<NodeId> scored;
    std::vector<NodeId> expanded;
    std::optional<Hit> best;
};

struct QueryResult {
    std::vector<SegmentResult> segments;
    std::optional<Hit> best;
};

QueryResult search(const std::vector<Segment>& segments, const Query& query,
                   std::size_t scan_threshold);

} // namespace review
