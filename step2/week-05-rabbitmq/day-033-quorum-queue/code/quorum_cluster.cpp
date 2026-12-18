#include "quorum_cluster.hpp"

#include <algorithm>

const char* quorumWriteStatusName(QuorumWriteStatus st)
{
    switch (st) {
    case QuorumWriteStatus::kConfirmed:
        return "CONFIRMED";
    case QuorumWriteStatus::kNoQuorum:
        return "NO_QUORUM";
    }
    return "UNKNOWN";
}

QuorumCluster::QuorumCluster()
{
    nodes_.resize(3);
    for (int i = 0; i < 3; ++i) {
        nodes_[static_cast<size_t>(i)].id = i;
        nodes_[static_cast<size_t>(i)].alive = true;
        nodes_[static_cast<size_t>(i)].current_term = 1;
    }
    leader_id_ = 0;
}

size_t QuorumCluster::aliveCount() const
{
    size_t cnt = 0;
    for (const auto& n : nodes_) {
        if (n.alive) {
            ++cnt;
        }
    }
    return cnt;
}

uint64_t QuorumCluster::currentTerm() const
{
    if (leader_id_ >= 0 && nodes_[static_cast<size_t>(leader_id_)].alive) {
        return nodes_[static_cast<size_t>(leader_id_)].current_term;
    }
    uint64_t max_term = 0;
    for (const auto& n : nodes_) {
        max_term = std::max(max_term, n.current_term);
    }
    return max_term;
}

size_t QuorumCluster::leaderQueueDepth() const
{
    if (leader_id_ < 0) {
        return 0;
    }
    return nodes_[static_cast<size_t>(leader_id_)].fifo_queue.size();
}

void QuorumCluster::applyCommittedTo(ReplicaNode& n)
{
    while (n.last_applied < n.commit_index && n.last_applied < n.log.size()) {
        const RaftLogEntry& e = n.log[static_cast<size_t>(n.last_applied)];
        if (e.kind == RaftCmdKind::kEnqueue) {
            n.fifo_queue.push_back(QuorumMsg{e.msg_id, e.payload});
        } else if (e.kind == RaftCmdKind::kConsumeAck) {
            if (!n.fifo_queue.empty() && n.fifo_queue.front().msg_id == e.msg_id) {
                n.fifo_queue.pop_front();
            } else {
                for (auto it = n.fifo_queue.begin(); it != n.fifo_queue.end(); ++it) {
                    if (it->msg_id == e.msg_id) {
                        n.fifo_queue.erase(it);
                        break;
                    }
                }
            }
            n.acked_ids.insert(e.msg_id);
        }
        ++n.last_applied;
    }
}

void QuorumCluster::syncFollowerFromLeader(ReplicaNode& follower, const ReplicaNode& leader)
{
    // 按 Raft 日志一致化：截断旧 Leader 遗留的未提交冲突尾部，再补齐已提交日志。
    if (follower.log.size() > follower.commit_index) {
        follower.log.resize(static_cast<size_t>(follower.commit_index));
    }
    while (follower.log.size() < leader.log.size()) {
        follower.log.push_back(leader.log[follower.log.size()]);
    }
    follower.current_term = leader.current_term;
    follower.commit_index = leader.commit_index;
    applyCommittedTo(follower);
}

QuorumWriteStatus QuorumCluster::publish(const std::string& msg_id, const std::string& payload)
{
    if (leader_id_ < 0 || !nodes_[static_cast<size_t>(leader_id_)].alive) {
        if (!electLeader()) {
            return QuorumWriteStatus::kNoQuorum;
        }
    }
    if (aliveCount() < quorumSize()) {
        return QuorumWriteStatus::kNoQuorum;
    }

    ReplicaNode& leader = nodes_[static_cast<size_t>(leader_id_)];
    const uint64_t next_idx = leader.log.size() + 1;
    leader.log.push_back(RaftLogEntry{next_idx, leader.current_term, RaftCmdKind::kEnqueue, msg_id, payload});

    size_t replicated = 1;  // Leader 自身 1 票
    for (auto& n : nodes_) {
        if (n.id == leader_id_ || !n.alive) {
            continue;
        }
        syncFollowerFromLeader(n, leader);
        ++replicated;
    }

    if (replicated < quorumSize()) {
        return QuorumWriteStatus::kNoQuorum;
    }

    leader.commit_index = next_idx;
    applyCommittedTo(leader);
    for (auto& n : nodes_) {
        if (n.id != leader_id_ && n.alive) {
            n.commit_index = leader.commit_index;
            applyCommittedTo(n);
        }
    }
    return QuorumWriteStatus::kConfirmed;
}

bool QuorumCluster::injectUncommittedOnLeader(const std::string& msg_id, const std::string& payload)
{
    if (leader_id_ < 0 || !nodes_[static_cast<size_t>(leader_id_)].alive) {
        return false;
    }
    ReplicaNode& leader = nodes_[static_cast<size_t>(leader_id_)];
    const uint64_t next_idx = leader.log.size() + 1;
    // 故意不复制到任何 Follower，也不推进 commit_index（尚未回 confirm）。
    leader.log.push_back(RaftLogEntry{next_idx, leader.current_term, RaftCmdKind::kEnqueue, msg_id, payload});
    return true;
}

bool QuorumCluster::consumeAndAck(QuorumMsg& out_msg)
{
    if (leader_id_ < 0 || !nodes_[static_cast<size_t>(leader_id_)].alive ||
        aliveCount() < quorumSize()) {
        return false;
    }
    ReplicaNode& leader = nodes_[static_cast<size_t>(leader_id_)];
    if (leader.fifo_queue.empty()) {
        return false;
    }
    out_msg = leader.fifo_queue.front();

    const uint64_t next_idx = leader.log.size() + 1;
    leader.log.push_back(RaftLogEntry{
        next_idx, leader.current_term, RaftCmdKind::kConsumeAck, out_msg.msg_id, ""});

    for (auto& n : nodes_) {
        if (n.id != leader_id_ && n.alive) {
            syncFollowerFromLeader(n, leader);
        }
    }
    leader.commit_index = next_idx;
    applyCommittedTo(leader);
    for (auto& n : nodes_) {
        if (n.id != leader_id_ && n.alive) {
            n.commit_index = leader.commit_index;
            applyCommittedTo(n);
        }
    }
    return true;
}

void QuorumCluster::crashNode(int node_id)
{
    nodes_.at(static_cast<size_t>(node_id)).alive = false;
    if (leader_id_ == node_id) {
        leader_id_ = -1;
    }
}

bool QuorumCluster::electLeader()
{
    if (aliveCount() < quorumSize()) {
        leader_id_ = -1;
        return false;
    }
    int best_id = -1;
    for (const auto& n : nodes_) {
        if (!n.alive) {
            continue;
        }
        if (best_id < 0 ||
            n.commit_index > nodes_[static_cast<size_t>(best_id)].commit_index) {
            best_id = n.id;
        }
    }
    if (best_id < 0) {
        return false;
    }
    const uint64_t new_term = currentTerm() + 1;
    leader_id_ = best_id;
    ReplicaNode& new_leader = nodes_[static_cast<size_t>(leader_id_)];
    new_leader.current_term = new_term;
    applyCommittedTo(new_leader);

    for (auto& n : nodes_) {
        if (n.id != leader_id_ && n.alive) {
            syncFollowerFromLeader(n, new_leader);
        }
    }
    return true;
}

void QuorumCluster::recoverNode(int node_id)
{
    ReplicaNode& n = nodes_.at(static_cast<size_t>(node_id));
    n.alive = true;
    if (leader_id_ >= 0 && nodes_[static_cast<size_t>(leader_id_)].alive) {
        syncFollowerFromLeader(n, nodes_[static_cast<size_t>(leader_id_)]);
    } else if (aliveCount() >= quorumSize()) {
        electLeader();
    }
}
