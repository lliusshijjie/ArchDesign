// hotspot.hpp
//
// Day 53 热点检测、热键加盐打散（Scatter-Gather）与范围分片分裂。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace archdesign {

struct HotspotInfo {
    std::string key;
    std::uint64_t count = 0;
    double share = 0.0;
};

class HotspotDetector {
public:
    void record(const std::string& key, std::uint64_t count = 1);
    std::vector<HotspotInfo> hot_keys(double min_share_threshold) const;
    double max_share() const;
    std::uint64_t total_hits() const { return total_; }

private:
    std::map<std::string, std::uint64_t> counts_;
    std::uint64_t total_ = 0;
};

class HotKeySalter {
public:
    explicit HotKeySalter(std::size_t salt_buckets = 8);

    std::size_t salt_buckets() const { return salt_buckets_; }
    std::string salted_key(const std::string& base_key, std::uint64_t request_seq) const;
    std::vector<std::string> all_salted_keys(const std::string& base_key) const;

    void increment(std::map<std::string, std::int64_t>& counters, const std::string& base_key,
                   std::uint64_t request_seq, std::int64_t delta = 1) const;
    std::int64_t scatter_gather_sum(const std::map<std::string, std::int64_t>& counters,
                                    const std::string& base_key) const;

private:
    std::size_t salt_buckets_ = 8;
};

struct RangeShard {
    std::string start_key;
    std::string end_key;  // 空字符串表示 +inf
    std::string owner_node;
};

class RangeShardMap {
public:
    void add_range(const std::string& start_key, const std::string& end_key,
                   const std::string& owner_node);
    std::string locate(const std::string& key) const;
    bool split_range(const std::string& split_key, const std::string& new_owner_node);

    const std::vector<RangeShard>& shards() const { return shards_; }
    std::size_t size() const { return shards_.size(); }

private:
    std::vector<RangeShard> shards_;
};

}  // namespace archdesign
