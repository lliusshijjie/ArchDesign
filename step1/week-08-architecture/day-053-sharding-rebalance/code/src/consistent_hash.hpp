// consistent_hash.hpp
//
// Day 53 带虚拟节点的一致性哈希环。

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "common.hpp"

namespace archdesign {

class ConsistentHashRing {
public:
    explicit ConsistentHashRing(std::size_t vnodes_per_node = 128);

    void add_node(const std::string& node);
    void remove_node(const std::string& node);

    std::string locate(std::string_view key) const;
    std::vector<std::string> locate_n(std::string_view key, std::size_t replicas) const;

    std::size_t node_count() const { return nodes_.size(); }
    std::size_t vnode_count() const { return ring_.size(); }
    bool empty() const { return ring_.empty(); }

private:
    std::size_t vnodes_per_node_ = 128;
    std::set<std::string> nodes_;
    std::map<std::uint64_t, std::string> ring_;
};

}  // namespace archdesign
