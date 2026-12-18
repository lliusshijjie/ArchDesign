#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <vector>

enum class RaftCmdKind {
    kEnqueue,
    kConsumeAck
};

struct RaftLogEntry {
    uint64_t index = 0;  // 1-based Raft log index
    uint64_t term = 0;
    RaftCmdKind kind = RaftCmdKind::kEnqueue;
    std::string msg_id;
    std::string payload;
};

enum class QuorumWriteStatus {
    kConfirmed,
    kNoQuorum
};

const char* quorumWriteStatusName(QuorumWriteStatus st);

struct QuorumMsg {
    std::string msg_id;
    std::string payload;
};

struct ReplicaNode {
    int id = 0;
    bool alive = true;
    uint64_t current_term = 1;
    std::vector<RaftLogEntry> log;
    uint64_t commit_index = 0;
    uint64_t last_applied = 0;
    std::deque<QuorumMsg> fifo_queue;
    std::set<std::string> acked_ids;
};

// 模拟 3 节点 RabbitMQ Quorum Queue（对应 rabbit_quorum_queue.erl + rabbit_fifo.erl / Ra）。
class QuorumCluster {
public:
    QuorumCluster();

    // 向当前 Leader 发布消息：只有成功复制到多数派（>=2/3）才提交状态机并返回 kConfirmed。
    QuorumWriteStatus publish(const std::string& msg_id, const std::string& payload);

    // 模拟已落到旧 Leader 本地日志但尚未复制到多数派（未回 confirm）的未提交条目。
    bool injectUncommittedOnLeader(const std::string& msg_id, const std::string& payload);

    // 消费者从 Leader 弹出队首消息并把 ACK 复制到多数派，防止切主后重复唤醒已 ACK 消息。
    bool consumeAndAck(QuorumMsg& out_msg);

    void crashNode(int node_id);
    bool electLeader();
    void recoverNode(int node_id);

    int leaderId() const { return leader_id_; }
    size_t aliveCount() const;
    size_t quorumSize() const { return 2; }
    uint64_t currentTerm() const;
    size_t leaderQueueDepth() const;
    const ReplicaNode& node(int node_id) const { return nodes_.at(static_cast<size_t>(node_id)); }

private:
    void applyCommittedTo(ReplicaNode& n);
    void syncFollowerFromLeader(ReplicaNode& follower, const ReplicaNode& leader);

    std::vector<ReplicaNode> nodes_;
    int leader_id_ = 0;
};
