#include "cluster.hpp"

#include <algorithm>
#include <vector>

namespace archdesign {

RaftCluster::RaftCluster(int node_count, int base_timeout, int lease_duration)
    : lease_duration_(lease_duration) {
    ClusterConfig cfg;
    for (int i = 0; i < node_count; ++i) cfg.voters.insert(i);
    for (int i = 0; i < node_count; ++i) {
        nodes_[i] = std::make_unique<RaftNode>(i, cfg, base_timeout + i, lease_duration_);
    }
}

void RaftCluster::add_node(NodeId id, ClusterConfig initial_config, int timeout) {
    nodes_[id] = std::make_unique<RaftNode>(id, std::move(initial_config), timeout,
                                            lease_duration_);
}

void RaftCluster::tick() {
    ++current_tick_;

    std::vector<NodeId> started;
    for (auto& [id, n] : nodes_) {
        if (n->tick()) started.push_back(id);
    }

    for (NodeId id : started) {
        RaftNode& candidate = node(id);
        const RequestVote request = candidate.make_request_vote();
        for (const auto& [peer, peer_node] : nodes_) {
            if (peer == id || !connected(id, peer)) continue;
            const VoteResponse response = peer_node->handle_request_vote(request);
            candidate.handle_vote_response(peer, response);
        }
    }

    // 收集当前 leader 列表，避免迭代时状态变更影响逻辑。
    std::vector<NodeId> leaders;
    for (const auto& [id, n] : nodes_) {
        if (n->role() == Role::Leader) leaders.push_back(id);
    }

    for (NodeId lid : leaders) {
        RaftNode& leader_node = node(lid);
        if (leader_node.role() != Role::Leader) continue;
        std::set<NodeId> acked_peers;
        const std::set<NodeId> peers = leader_node.replication_peers();
        for (NodeId peer : peers) {
            if (!has_node(peer) || !connected(lid, peer)) continue;
            if (leader_node.needs_snapshot(peer)) {
                ++snapshot_rpc_count_;
                const InstallSnapshot snap_req = leader_node.make_install_snapshot();
                const InstallSnapshotResponse snap_resp =
                    node(peer).handle_install_snapshot(snap_req);
                leader_node.handle_install_snapshot_response(peer, snap_resp);
                if (snap_resp.term == leader_node.term()) acked_peers.insert(peer);
            } else {
                const AppendEntries request = leader_node.make_append_entries(peer);
                const AppendEntriesResponse response = node(peer).handle_append_entries(request);
                leader_node.handle_append_response(peer, response);
                if (response.term == leader_node.term()) acked_peers.insert(peer);
            }
            if (leader_node.role() != Role::Leader) break;
        }
        if (leader_node.role() == Role::Leader) {
            leader_node.refresh_lease(current_tick_, acked_peers);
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
    for (const auto& [id, n] : nodes_) {
        if (n->role() == Role::Leader) return id;
    }
    return -1;
}

int RaftCluster::leader_count() const {
    int count = 0;
    for (const auto& [id, n] : nodes_) {
        if (n->role() == Role::Leader) ++count;
    }
    return count;
}

bool RaftCluster::propose(const std::string& command) {
    const NodeId lid = leader();
    if (lid < 0) return false;
    return node(lid).propose(command);
}

ReadResult RaftCluster::read_index(NodeId target, const std::string& key) {
    if (!has_node(target)) return ReadResult{ReadStatus::NotLeader, "", 0};
    RaftNode& n = node(target);
    if (n.role() != Role::Leader) return ReadResult{ReadStatus::NotLeader, "", 0};
    if (!n.has_committed_current_term()) {
        return ReadResult{ReadStatus::NoCurrentTermCommit, "", 0};
    }

    const LogIndex idx = n.commit_index();
    const Term start_term = n.term();
    std::set<NodeId> acks;
    acks.insert(target);

    const AppendEntries hb = n.make_heartbeat();
    for (NodeId peer : n.config().all_voters()) {
        if (peer == target || !has_node(peer) || !connected(target, peer)) continue;
        ++read_rpc_count_;
        const AppendEntriesResponse resp = node(peer).handle_append_entries(hb);
        if (resp.term > n.term()) {
            n.handle_append_response(peer, resp);
            return ReadResult{ReadStatus::NotLeader, "", idx};
        }
        if (resp.term == start_term) acks.insert(peer);
    }

    if (n.role() != Role::Leader || n.term() != start_term) {
        return ReadResult{ReadStatus::NotLeader, "", idx};
    }
    if (!n.config().has_quorum(acks)) {
        return ReadResult{ReadStatus::QuorumLost, "", idx};
    }

    n.refresh_lease(current_tick_, acks);
    n.apply_committed();
    return n.read_from_state_machine(key, idx);
}

ReadResult RaftCluster::lease_read(NodeId target, const std::string& key) {
    if (!has_node(target)) return ReadResult{ReadStatus::NotLeader, "", 0};
    return node(target).lease_read(key, current_tick_);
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
    for (const auto& [peer, n] : nodes_) {
        if (peer != node_id) disconnect(node_id, peer);
    }
}

void RaftCluster::reconnect_all() { disconnected_.clear(); }

bool RaftCluster::connected(NodeId a, NodeId b) const { return !is_disconnected(a, b); }

bool RaftCluster::is_disconnected(NodeId a, NodeId b) const {
    if (a > b) std::swap(a, b);
    return disconnected_.count({a, b}) != 0;
}

RaftNode& RaftCluster::node(NodeId id) { return *nodes_.at(id); }

const RaftNode& RaftCluster::node(NodeId id) const { return *nodes_.at(id); }

bool RaftCluster::has_node(NodeId id) const { return nodes_.find(id) != nodes_.end(); }

int RaftCluster::size() const { return static_cast<int>(nodes_.size()); }

Tick RaftCluster::current_tick() const { return current_tick_; }

std::uint64_t RaftCluster::read_rpc_count() const { return read_rpc_count_; }

std::uint64_t RaftCluster::snapshot_rpc_count() const { return snapshot_rpc_count_; }

void RaftCluster::reset_counters() {
    read_rpc_count_ = 0;
    snapshot_rpc_count_ = 0;
}

}  // namespace archdesign
