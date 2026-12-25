// hotspot.cpp
//
// Day 53 热点检测、加盐与范围分片实现。

#include "hotspot.hpp"

#include <algorithm>

namespace archdesign {

void HotspotDetector::record(const std::string& key, std::uint64_t count) {
    counts_[key] += count;
    total_ += count;
}

std::vector<HotspotInfo> HotspotDetector::hot_keys(double min_share_threshold) const {
    std::vector<HotspotInfo> result;
    if (total_ == 0) {
        return result;
    }
    for (const auto& [k, c] : counts_) {
        const double share = static_cast<double>(c) / static_cast<double>(total_);
        if (share >= min_share_threshold) {
            result.push_back(HotspotInfo{k, c, share});
        }
    }
    std::sort(result.begin(), result.end(), [](const HotspotInfo& a, const HotspotInfo& b) {
        return a.count > b.count;
    });
    return result;
}

double HotspotDetector::max_share() const {
    if (total_ == 0) {
        return 0.0;
    }
    std::uint64_t mx = 0;
    for (const auto& [_, c] : counts_) {
        mx = std::max(mx, c);
    }
    return static_cast<double>(mx) / static_cast<double>(total_);
}

HotKeySalter::HotKeySalter(std::size_t salt_buckets)
    : salt_buckets_(std::max<std::size_t>(1, salt_buckets)) {}

std::string HotKeySalter::salted_key(const std::string& base_key,
                                     std::uint64_t request_seq) const {
    return base_key + "#s" + std::to_string(request_seq % salt_buckets_);
}

std::vector<std::string> HotKeySalter::all_salted_keys(const std::string& base_key) const {
    std::vector<std::string> keys;
    keys.reserve(salt_buckets_);
    for (std::size_t i = 0; i < salt_buckets_; ++i) {
        keys.push_back(base_key + "#s" + std::to_string(i));
    }
    return keys;
}

void HotKeySalter::increment(std::map<std::string, std::int64_t>& counters,
                             const std::string& base_key, std::uint64_t request_seq,
                             std::int64_t delta) const {
    counters[salted_key(base_key, request_seq)] += delta;
}

std::int64_t HotKeySalter::scatter_gather_sum(const std::map<std::string, std::int64_t>& counters,
                                              const std::string& base_key) const {
    std::int64_t sum = 0;
    for (std::size_t i = 0; i < salt_buckets_; ++i) {
        auto it = counters.find(base_key + "#s" + std::to_string(i));
        if (it != counters.end()) {
            sum += it->second;
        }
    }
    return sum;
}

void RangeShardMap::add_range(const std::string& start_key, const std::string& end_key,
                              const std::string& owner_node) {
    shards_.push_back(RangeShard{start_key, end_key, owner_node});
    std::sort(shards_.begin(), shards_.end(), [](const RangeShard& a, const RangeShard& b) {
        return a.start_key < b.start_key;
    });
}

std::string RangeShardMap::locate(const std::string& key) const {
    for (const auto& r : shards_) {
        const bool ge_start = key >= r.start_key;
        const bool lt_end = r.end_key.empty() || key < r.end_key;
        if (ge_start && lt_end) {
            return r.owner_node;
        }
    }
    return {};
}

bool RangeShardMap::split_range(const std::string& split_key, const std::string& new_owner_node) {
    for (std::size_t i = 0; i < shards_.size(); ++i) {
        const auto& r = shards_[i];
        const bool after_start = split_key > r.start_key;
        const bool before_end = r.end_key.empty() || split_key < r.end_key;
        if (after_start && before_end) {
            const std::string old_end = r.end_key;
            shards_[i].end_key = split_key;
            shards_.insert(shards_.begin() + static_cast<std::ptrdiff_t>(i + 1),
                           RangeShard{split_key, old_end, new_owner_node});
            return true;
        }
    }
    return false;
}

}  // namespace archdesign
