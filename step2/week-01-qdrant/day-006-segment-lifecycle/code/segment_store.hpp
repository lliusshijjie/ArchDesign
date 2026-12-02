#pragma once

#include "top_k.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

struct PointVersion {
    std::uint64_t sequence;
    std::optional<Coordinates> vector;
};

using SegmentRows = std::map<int, PointVersion>;

struct SegmentView {
    std::vector<std::shared_ptr<const SegmentRows>> sealed;
    SegmentRows writable;
};

class SegmentStore {
public:
    explicit SegmentStore(std::vector<SegmentRows> sealed);

    void upsert(int id, Coordinates vector);
    void erase(int id);
    SegmentView read_view() const;

    void begin_rebuild();
    void publish_rebuild();
    void cancel_rebuild();

private:
    std::vector<std::shared_ptr<const SegmentRows>> sealed_;
    SegmentRows writable_;
    std::optional<SegmentRows> pending_;
    std::uint64_t sequence_ = 0;
};

SearchResult search_visible(const SegmentView& view, Coordinates query, std::size_t top);
