#include "cluster.hpp"

#include <algorithm>

namespace archdesign {

RaftCluster::RaftCluster(int node_count, int base_timeout) {
    for (int i = 0; i < node_count; ++i) {
        nodes_.push_back(std::make_unique<RaftNode>(i, node_count, base_timeout + i));
    }
}

void RaftCluster::tick() {
    std::vector<NodeId> started;
    for (auto& node : nodes_) {
        if (node->tick()) started.push_back(node->id());
    }

    // 候选人拉票。
    for (NodeId id : started) {
        RaftNode& candidate = node(id);
        const RequestVote request = candidate.make_request_vote();
        for (NodeId peer = 0; peer < size(); ++peer) {
            if (peer == id || !connected(id, peer)) continue;
            const VoteResponse response = node(peer).handle_request_vote(request);
            candidate.handle_vote_response(peer, response);
        }
    }

    // leader 复制/心跳。
    for (auto& leader : nodes_) {
        if (leader->role() != Role::Leader) continue;
        for (NodeId peer = 0; peer < size(); ++peer) {
            if (peer == leader->id() || !connected(leader->id(), peer)) continue;
            const AppendEntries request = leader->make_append_entries(peer);
            const AppendEntriesResponse response = node(peer).handle_append_entries(request);
            leader->handle_append_response(peer, response);
        }
    }
}

bool RaftCluster::run_until_leader(int max_ticks) {
    for (int i = 0; i < max_ticks; ++i) {
        tick();
        if (leader_count() > 0) return true;
    }
    return false;
}

NodeId RaftCluster::leader() const {
    for (const auto& node : nodes_) {
        if (node->role() == Role::Leader) return node->id();
    }
    return -1;
}

int RaftCluster::leader_count() const {
    int count = 0;
    for (const auto& node : nodes_) {
        if (node->role() == Role::Leader) ++count;
    }
    return count;
}

bool RaftCluster::propose(const std::string& command) {
    for (const auto& node : nodes_) {
        if (node->role() == Role::Leader) return node->propose(command);
    }
    return false;
}

void RaftCluster::disconnect(NodeId a, NodeId b) {
    if (a == b) return;
    if (a > b) std::swap(a, b);
    disconnected_.insert({a, b});
}

void RaftCluster::reconnect(NodeId a, NodeId b) {
    if (a > b) std::swap(a, b);
    disconnected_.erase({a, b});
}

void RaftCluster::isolate(NodeId node_id) {
    for (NodeId peer = 0; peer < size(); ++peer) {
        if (peer != node_id) disconnect(node_id, peer);
    }
}

void RaftCluster::reconnect_all() { disconnected_.clear(); }

bool RaftCluster::connected(NodeId a, NodeId b) const { return !is_disconnected(a, b); }

bool RaftCluster::is_disconnected(NodeId a, NodeId b) const {
    if (a > b) std::swap(a, b);
    return disconnected_.count({a, b}) != 0;
}

RaftNode& RaftCluster::node(NodeId id) {
    return *nodes_.at(static_cast<std::size_t>(id));
}

const RaftNode& RaftCluster::node(NodeId id) const {
    return *nodes_.at(static_cast<std::size_t>(id));
}

int RaftCluster::size() const { return static_cast<int>(nodes_.size()); }

}  // namespace archdesign
