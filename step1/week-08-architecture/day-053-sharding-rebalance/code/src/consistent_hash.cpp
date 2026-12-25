// consistent_hash.cpp
//
// Day 53 一致性哈希环实现。

#include "consistent_hash.hpp"

#include <algorithm>
#include <unordered_set>

namespace archdesign {

ConsistentHashRing::ConsistentHashRing(std::size_t vnodes_per_node)
    : vnodes_per_node_(std::max<std::size_t>(1, vnodes_per_node)) {}

void ConsistentHashRing::add_node(const std::string& node) {
    if (!nodes_.insert(node).second) {
        return;
    }
    for (std::size_t i = 0; i < vnodes_per_node_; ++i) {
        const std::uint64_t token = hash64(node + "#vn" + std::to_string(i));
        ring_[token] = node;
    }
}

void ConsistentHashRing::remove_node(const std::string& node) {
    if (nodes_.erase(node) == 0) {
        return;
    }
    for (auto it = ring_.begin(); it != ring_.end();) {
        if (it->second == node) {
            it = ring_.erase(it);
        } else {
            ++it;
        }
    }
}

std::string ConsistentHashRing::locate(std::string_view key) const {
    if (ring_.empty()) {
        return {};
    }
    const std::uint64_t h = hash64(extract_hash_tag(key));
    auto it = ring_.lower_bound(h);
    if (it == ring_.end()) {
        it = ring_.begin();
    }
    return it->second;
}

std::vector<std::string> ConsistentHashRing::locate_n(std::string_view key,
                                                      std::size_t replicas) const {
    std::vector<std::string> result;
    if (ring_.empty() || replicas == 0) {
        return result;
    }
    const std::size_t want = std::min(replicas, nodes_.size());
    result.reserve(want);
    std::unordered_set<std::string> seen;

    const std::uint64_t h = hash64(extract_hash_tag(key));
    auto it = ring_.lower_bound(h);
    if (it == ring_.end()) {
        it = ring_.begin();
    }
    const auto start = it;
    do {
        if (seen.insert(it->second).second) {
            result.push_back(it->second);
            if (result.size() == want) {
                break;
            }
        }
        ++it;
        if (it == ring_.end()) {
            it = ring_.begin();
        }
    } while (it != start);

    return result;
}

}  // namespace archdesign
