#include "payload_index.hpp"

#include <algorithm>

Route route_from_bounds(Bounds bounds, std::size_t scan_threshold) {
    if (bounds.max < scan_threshold) {
        return Route::scan;
    }
    if (bounds.min > scan_threshold) {
        return Route::graph;
    }
    return Route::sample;
}

PayloadIndex::PayloadIndex(std::span<const Payload> payloads) {
    days_.reserve(payloads.size());
    for (NodeId id = 0; id < payloads.size(); ++id) {
        const auto& payload = payloads[id];
        by_tenant_[payload.tenant].push_back({payload.day, id});
        days_.push_back(payload.day);
    }
    std::ranges::sort(days_);
    for (auto& [tenant, postings] : by_tenant_) {
        std::ranges::stable_sort(postings, {}, &Posting::day);
    }
}

Bounds PayloadIndex::estimate(const Filter& filter) const {
    const auto tenant = by_tenant_.find(filter.tenant);
    if (tenant == by_tenant_.end()) {
        return {0, 0};
    }

    const auto first = std::ranges::lower_bound(days_, filter.first_day);
    const auto last = std::ranges::lower_bound(first, days_.end(), filter.end_day);
    const auto days_count = static_cast<std::size_t>(last - first);
    const auto tenant_count = tenant->second.size();
    const auto outside_range = days_.size() - days_count;
    const auto lower = tenant_count > outside_range ? tenant_count - outside_range : 0;
    return {lower, std::min(tenant_count, days_count)};
}

std::vector<NodeId> PayloadIndex::matching(const Filter& filter) const {
    const auto tenant = by_tenant_.find(filter.tenant);
    if (tenant == by_tenant_.end()) {
        return {};
    }

    const auto& postings = tenant->second;
    const auto first = std::ranges::lower_bound(postings, filter.first_day, {}, &Posting::day);
    const auto last = std::ranges::lower_bound(first, postings.end(), filter.end_day, {}, &Posting::day);
    std::vector<NodeId> ids;
    ids.reserve(static_cast<std::size_t>(last - first));
    for (auto entry = first; entry != last; ++entry) {
        ids.push_back(entry->id);
    }
    return ids;
}
