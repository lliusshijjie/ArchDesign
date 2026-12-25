#include "redlock.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

RedlockCluster::RedlockCluster(int node_count, double drift_factor)
    : drift_factor_(drift_factor), nodes_(static_cast<std::size_t>(std::max(1, node_count))) {}

int RedlockCluster::quorum() const { return static_cast<int>(nodes_.size()) / 2 + 1; }

LockResult RedlockCluster::acquire(const std::string& key, const std::string& owner, Ms ttl_ms,
                                   Ms client_now_ms) {
    Ms elapsed = 0;
    std::vector<std::size_t> granted;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        Node& n = nodes_[i];
        elapsed += n.latency_ms;
        if (n.down) continue;
        const Ms node_now = client_now_ms + elapsed + n.clock_offset_ms;
        if (n.redis.set_nx_px(key, owner, ttl_ms, node_now)) {
            granted.push_back(i);
        }
    }

    const Ms drift = static_cast<Ms>(std::ceil(static_cast<double>(ttl_ms) * drift_factor_)) + 2;
    const Ms validity = ttl_ms - elapsed - drift;
    if (static_cast<int>(granted.size()) >= quorum() && validity > 0) {
        return LockResult{true, owner, 0, 0, validity};
    }

    // 获取失败必须回滚已在少数节点上拿到的锁。
    for (std::size_t idx : granted) {
        Node& n = nodes_[idx];
        n.redis.unlock_safe(key, owner, client_now_ms + elapsed + n.clock_offset_ms);
    }
    return LockResult{false, owner, 0, 0, 0};
}

void RedlockCluster::release(const std::string& key, const std::string& owner, Ms client_now_ms) {
    for (auto& n : nodes_) {
        if (!n.down) {
            (void)n.redis.unlock_safe(key, owner, client_now_ms + n.clock_offset_ms);
        }
    }
}

void RedlockCluster::set_node_down(int idx, bool down) {
    nodes_.at(static_cast<std::size_t>(idx)).down = down;
}

void RedlockCluster::set_node_latency(int idx, Ms latency_ms) {
    nodes_.at(static_cast<std::size_t>(idx)).latency_ms = std::max<Ms>(0, latency_ms);
}

void RedlockCluster::jump_clock(int idx, Ms delta_ms) {
    nodes_.at(static_cast<std::size_t>(idx)).clock_offset_ms += delta_ms;
}

std::set<std::string> RedlockCluster::active_holders(const std::string& key, Ms client_now_ms) {
    std::map<std::string, int> votes;
    for (auto& n : nodes_) {
        if (n.down) continue;
        auto owner = n.redis.owner_of(key, client_now_ms + n.clock_offset_ms);
        if (owner.has_value()) ++votes[*owner];
    }
    std::set<std::string> holders;
    for (const auto& [owner, count] : votes) {
        if (count >= quorum()) holders.insert(owner);
    }
    return holders;
}

}  // namespace archdesign
