#pragma once

#include "graph_search.hpp"

#include <cstddef>
#include <map>
#include <span>
#include <vector>

struct Payload {
    char tenant;
    int day;
};

struct Filter {
    char tenant;
    int first_day;
    int end_day;
};

struct Bounds {
    std::size_t min;
    std::size_t max;

    bool operator==(const Bounds&) const = default;
};

enum class Route { scan, graph, sample };

Route route_from_bounds(Bounds bounds, std::size_t scan_threshold);

class PayloadIndex {
public:
    explicit PayloadIndex(std::span<const Payload> payloads);

    Bounds estimate(const Filter& filter) const;
    std::vector<NodeId> matching(const Filter& filter) const;

private:
    struct Posting {
        int day;
        NodeId id;
    };

    std::map<char, std::vector<Posting>> by_tenant_;
    std::vector<int> days_;
};
