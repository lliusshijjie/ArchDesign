#include "zab_cluster.hpp"

#include <algorithm>
#include <queue>

namespace archdesign {

ZabNode::ZabNode(NodeId id) : id_(id) {}

bool ZabNode::receive_proposal(std::uint32_t leader_epoch, const Proposal& prop) {
    // Epoch fencing：拒绝旧 epoch 的提议。
    if (leader_epoch < epoch_) return false;
    if (leader_epoch > epoch_) epoch_ = leader_epoch;
    if (prop.zxid <= last_zxid_) return false;
    history_.push_back(prop);
    last_zxid_ = prop.zxid;
    return true;
}

void ZabNode::receive_commit(Zxid zxid) { commit_up_to(zxid); }

void ZabNode::sync_trunc_and_diff(std::uint32_t new_epoch, Zxid leader_committed_zxid,
                                  const std::vector<Proposal>& leader_history,
                                  const DataTreeSnapshot& leader_snap, bool use_snap) {
    epoch_ = new_epoch;
    if (use_snap) {
        history_ = leader_history;
        last_zxid_ = history_.empty() ? 0 : history_.back().zxid;
        committed_zxid_ = leader_committed_zxid;
        applied_count_ = 0;
        for (const auto& p : history_) {
            if (p.zxid <= leader_committed_zxid) ++applied_count_;
        }
        tree_.restore(leader_snap);
        return;
    }

    // 找到最长共同前缀，截断分叉后缀，然后补齐 DIFF。
    std::size_t common = 0;
    const std::size_t limit = std::min(history_.size(), leader_history.size());
    while (common < limit && history_[common].zxid == leader_history[common].zxid) {
        ++common;
    }
    if (common < history_.size()) {
        history_.resize(common);
    }
    for (std::size_t i = common; i < leader_history.size(); ++i) {
        history_.push_back(leader_history[i]);
    }
    last_zxid_ = history_.empty() ? 0 : history_.back().zxid;
    if (applied_count_ > history_.size()) applied_count_ = history_.size();
    commit_up_to(leader_committed_zxid);
}

NodeId ZabNode::id() const { return id_; }
ZabRole ZabNode::role() const { return role_; }
std::uint32_t ZabNode::epoch() const { return epoch_; }
Zxid ZabNode::last_zxid() const { return last_zxid_; }
Zxid ZabNode::committed_zxid() const { return committed_zxid_; }
const std::vector<Proposal>& ZabNode::history() const { return history_; }
DataTree& ZabNode::tree() { return tree_; }
const DataTree& ZabNode::tree() const { return tree_; }
void ZabNode::set_role(ZabRole role) { role_ = role; }
void ZabNode::set_epoch(std::uint32_t epoch) { epoch_ = epoch; }

void ZabNode::inject_uncommitted(const Proposal& prop) {
    history_.push_back(prop);
    last_zxid_ = std::max(last_zxid_, prop.zxid);
}

void ZabNode::append_leader_proposal(const Proposal& prop) {
    history_.push_back(prop);
    last_zxid_ = prop.zxid;
}

void ZabNode::mark_leader_committed(Zxid zxid) {
    committed_zxid_ = std::max(committed_zxid_, zxid);
    applied_count_ = history_.size();
}

void ZabNode::commit_up_to(Zxid zxid) {
    while (applied_count_ < history_.size() && history_[applied_count_].zxid <= zxid) {
        const Proposal& p = history_[applied_count_];
        (void)tree_.apply_txn(p.zxid, p.txn);
        committed_zxid_ = std::max(committed_zxid_, p.zxid);
        ++applied_count_;
    }
}

ZabCluster::ZabCluster(int node_count) {
    for (int i = 0; i < node_count; ++i) {
        nodes_.push_back(std::make_unique<ZabNode>(i));
    }
}

int ZabCluster::quorum() const { return size() / 2 + 1; }

std::vector<NodeId> ZabCluster::largest_connected_component() const {
    std::vector<bool> visited(static_cast<std::size_t>(size()), false);
    std::vector<NodeId> best;
    for (NodeId start = 0; start < size(); ++start) {
        if (visited[static_cast<std::size_t>(start)]) continue;
        std::vector<NodeId> comp;
        std::queue<NodeId> q;
        q.push(start);
        visited[static_cast<std::size_t>(start)] = true;
        while (!q.empty()) {
            const NodeId cur = q.front();
            q.pop();
            comp.push_back(cur);
            for (NodeId nxt = 0; nxt < size(); ++nxt) {
                if (!visited[static_cast<std::size_t>(nxt)] && connected(cur, nxt)) {
                    visited[static_cast<std::size_t>(nxt)] = true;
                    q.push(nxt);
                }
            }
        }
        if (comp.size() > best.size()) best = std::move(comp);
    }
    return best;
}

bool ZabCluster::elect_leader() {
    for (auto& n : nodes_) n->set_role(ZabRole::Looking);
    leader_id_ = -1;

    const std::vector<NodeId> comp = largest_connected_component();
    if (static_cast<int>(comp.size()) < quorum()) return false;

    // FastLeaderElection 规则：先比 committed/last_zxid，再比节点 id。
    NodeId best = comp.front();
    std::uint32_t max_epoch = 0;
    for (NodeId id : comp) {
        const ZabNode& cur = node(id);
        const ZabNode& b = node(best);
        max_epoch = std::max(max_epoch, cur.epoch());
        if (cur.committed_zxid() > b.committed_zxid() ||
            (cur.committed_zxid() == b.committed_zxid() && cur.last_zxid() > b.last_zxid()) ||
            (cur.committed_zxid() == b.committed_zxid() && cur.last_zxid() == b.last_zxid() &&
             cur.id() > b.id())) {
            best = id;
        }
    }

    const std::uint32_t new_epoch = max_epoch + 1;
    leader_id_ = best;
    next_counter_ = 1;

    ZabNode& leader_node = node(leader_id_);
    leader_node.set_role(ZabRole::Leading);
    leader_node.set_epoch(new_epoch);

    // 恢复阶段：对所有连通 follower 执行 TRUNC + DIFF。
    for (NodeId peer : comp) {
        if (peer == leader_id_) continue;
        ZabNode& follower = node(peer);
        follower.set_role(ZabRole::Following);
        sync_follower(leader_node, follower);
    }
    return true;
}

void ZabCluster::sync_follower(ZabNode& leader_node, ZabNode& follower) {
    const auto& lh = leader_node.history();
    const auto& fh = follower.history();
    std::size_t common = 0;
    const std::size_t limit = std::min(lh.size(), fh.size());
    while (common < limit && lh[common].zxid == fh[common].zxid) {
        ++common;
    }
    if (common < fh.size()) ++trunc_count_;
    if (common < lh.size()) ++diff_count_;
    follower.sync_trunc_and_diff(leader_node.epoch(), leader_node.committed_zxid(), lh,
                                 leader_node.tree().snapshot(), false);
}

NodeId ZabCluster::leader() const { return leader_id_; }
int ZabCluster::size() const { return static_cast<int>(nodes_.size()); }

void ZabCluster::disconnect(NodeId a, NodeId b) {
    if (a == b) return;
    if (a > b) std::swap(a, b);
    disconnected_.insert({a, b});
}

void ZabCluster::reconnect(NodeId a, NodeId b) {
    if (a > b) std::swap(a, b);
    disconnected_.erase({a, b});
}

void ZabCluster::isolate(NodeId node_id) {
    for (NodeId peer = 0; peer < size(); ++peer) {
        if (peer != node_id) disconnect(node_id, peer);
    }
}

void ZabCluster::reconnect_all() { disconnected_.clear(); }

bool ZabCluster::connected(NodeId a, NodeId b) const { return !is_disconnected(a, b); }

bool ZabCluster::is_disconnected(NodeId a, NodeId b) const {
    if (a > b) std::swap(a, b);
    return disconnected_.count({a, b}) != 0;
}

ZkResult ZabCluster::propose_txn(const Txn& txn) {
    if (leader_id_ < 0) return ZkResult{ZkError::NoLeader, txn.path, "", {}, 0};
    ZabNode& leader_node = node(leader_id_);
    const Zxid zxid = make_zxid(leader_node.epoch(), next_counter_++);
    const Proposal prop{zxid, txn};

    // 检查是否能拿到多数派 ACK。
    std::vector<NodeId> acked;
    acked.push_back(leader_id_);
    for (NodeId peer = 0; peer < size(); ++peer) {
        if (peer == leader_id_ || !connected(leader_id_, peer)) continue;
        if (node(peer).receive_proposal(leader_node.epoch(), prop)) {
            acked.push_back(peer);
        }
    }
    if (static_cast<int>(acked.size()) < quorum()) {
        return ZkResult{ZkError::NoLeader, txn.path, "", {}, zxid};
    }

    leader_node.append_leader_proposal(prop);
    const ZkResult res = leader_node.tree().apply_txn(zxid, txn);
    leader_node.mark_leader_committed(zxid);
    for (NodeId peer : acked) {
        if (peer == leader_id_) continue;
        node(peer).receive_commit(zxid);
    }
    return res;
}

void ZabCluster::inject_uncommitted(NodeId node_id, const Proposal& prop) {
    node(node_id).inject_uncommitted(prop);
}

SessionId ZabCluster::open_session(Ms timeout_ms, Ms now_ms) {
    return sessions_.create_session(timeout_ms, now_ms);
}

bool ZabCluster::heartbeat(SessionId session_id, Ms now_ms) {
    return sessions_.touch(session_id, now_ms);
}

std::vector<SessionId> ZabCluster::advance_time(Ms now_ms) {
    const std::vector<SessionId> expired = sessions_.collect_expired(now_ms);
    for (SessionId sid : expired) {
        Txn txn;
        txn.type = TxnType::CloseSession;
        txn.session_id = sid;
        (void)propose_txn(txn);
    }
    return expired;
}

bool ZabCluster::close_session(SessionId session_id) {
    if (!sessions_.close_session(session_id)) return false;
    Txn txn;
    txn.type = TxnType::CloseSession;
    txn.session_id = session_id;
    (void)propose_txn(txn);
    return true;
}

ZkResult ZabCluster::create(SessionId session_id, const std::string& path, const std::string& data,
                            CreateMode mode) {
    const bool ephemeral =
        (mode == CreateMode::Ephemeral || mode == CreateMode::EphemeralSequential);
    if (ephemeral && !sessions_.is_active(session_id)) {
        return ZkResult{ZkError::SessionExpired, path, "", {}, 0};
    }
    Txn txn;
    txn.type = TxnType::Create;
    txn.path = path;
    txn.data = data;
    txn.mode = mode;
    txn.session_id = session_id;
    return propose_txn(txn);
}

ZkResult ZabCluster::set_data(const std::string& path, const std::string& data,
                              std::int32_t expected_version) {
    Txn txn;
    txn.type = TxnType::SetData;
    txn.path = path;
    txn.data = data;
    txn.expected_version = expected_version;
    return propose_txn(txn);
}

ZkResult ZabCluster::del(const std::string& path, std::int32_t expected_version) {
    Txn txn;
    txn.type = TxnType::Delete;
    txn.path = path;
    txn.expected_version = expected_version;
    return propose_txn(txn);
}

ZkResult ZabCluster::get_data(const std::string& path, WatcherId watch_id) {
    if (leader_id_ < 0) return ZkResult{ZkError::NoLeader, path, "", {}, 0};
    return node(leader_id_).tree().get_data(path, watch_id);
}

ZkResult ZabCluster::exists(const std::string& path, WatcherId watch_id) {
    if (leader_id_ < 0) return ZkResult{ZkError::NoLeader, path, "", {}, 0};
    return node(leader_id_).tree().exists(path, watch_id);
}

std::pair<ZkError, std::vector<std::string>> ZabCluster::get_children(const std::string& path,
                                                                      WatcherId watch_id) {
    if (leader_id_ < 0) return {ZkError::NoLeader, {}};
    return node(leader_id_).tree().get_children(path, watch_id);
}

std::vector<WatchEvent> ZabCluster::poll_watches(WatcherId watcher_id) {
    if (leader_id_ < 0) return {};
    return node(leader_id_).tree().poll_events(watcher_id);
}

ZabNode& ZabCluster::node(NodeId id) { return *nodes_.at(static_cast<std::size_t>(id)); }
const ZabNode& ZabCluster::node(NodeId id) const {
    return *nodes_.at(static_cast<std::size_t>(id));
}
std::uint64_t ZabCluster::trunc_count() const { return trunc_count_; }
std::uint64_t ZabCluster::diff_count() const { return diff_count_; }

}  // namespace archdesign
