#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

struct PipelineMessage {
    std::string msg_id;
    std::string routing_key;
    std::string account;
    int64_t amount = 0;
    bool poison = false;
    bool redelivered = false;
    int delivery_count = 0;
    uint64_t broker_seq = 0;  // 每次发布在 Broker 侧分配的唯一实例序号，区分重复 msg_id 的不同投递
};

struct DeadLetterItem {
    PipelineMessage msg;
    std::string source_queue;
    std::string reason;
    int count = 1;
};

enum class PublishStatus {
    kConfirmed,
    kReturnedUnroutable,
    kDroppedUnroutable,
    kInDoubtDisconnected,
    kRejectedNoQuorum
};

const char* publishStatusName(PublishStatus st);

struct LabDelivery {
    uint64_t delivery_tag = 0;
    std::string consumer_id;
    PipelineMessage msg;
};

struct LabConsumerStats {
    std::string consumer_id;
    size_t prefetch = 0;
    size_t current_unacked = 0;
    size_t peak_unacked = 0;
    size_t delivered = 0;
    size_t acked = 0;
};

// 消费端幂等账本：拦截因发布端 in-doubt 重发或消费端崩溃重投导致的重复记账。
class IdempotentAccountStore {
public:
    bool applyCredit(const std::string& msg_id, const std::string& account, int64_t amount);
    int64_t balance(const std::string& account) const;
    size_t appliedCount() const { return applied_count_; }
    size_t dedupSkips() const { return dedup_skips_; }

private:
    std::set<std::string> seen_ids_;
    std::map<std::string, int64_t> balances_;
    size_t applied_count_ = 0;
    size_t dedup_skips_ = 0;
};

// 综合实验管道：组合 Topic 路由 + Publisher Confirm + 3 副本 Quorum 队列 + Prefetch + 手动 ACK + DLX/DLQ。
class ReliablePipeline {
public:
    explicit ReliablePipeline(int delivery_limit = 2);

    void addTopicBinding(std::string pattern);
    void registerConsumer(const std::string& consumer_id, size_t prefetch_count);

    // 发布链路：Topic 匹配 -> mandatory 检查 -> Quorum 多数派复制 -> Confirm（或模拟断连 in-doubt）。
    PublishStatus publish(const PipelineMessage& msg,
                          bool mandatory = true,
                          bool drop_confirm_before_client = false);
    std::vector<PipelineMessage> reconnectPublisher();

    // 消费链路：按 Prefetch 配额轮询投递、手动 ACK（复制到多数派）、NACK（超 delivery_limit 转入 DLQ）。
    bool deliverNext(LabDelivery& out_delivery);
    bool ack(const std::string& consumer_id, uint64_t delivery_tag);
    bool nack(const std::string& consumer_id, uint64_t delivery_tag, bool requeue);
    size_t disconnectConsumer(const std::string& consumer_id);

    // 副本与故障注入：崩溃或恢复 Quorum 节点（自动尝试切主并把未提交消费重置为 redelivered=true）。
    void crashQuorumNode(int node_id);
    void recoverQuorumNode(int node_id);

    int leaderId() const { return leader_id_; }
    size_t aliveQuorumNodes() const;
    uint64_t currentTerm() const;
    size_t readyCount() const;
    size_t totalUnackedCount() const;
    size_t returnedCount() const { return returned_.size(); }
    const std::vector<DeadLetterItem>& dlq() const { return dlq_; }
    LabConsumerStats consumerStats(const std::string& consumer_id) const;

private:
    enum class LogOp {
        kEnqueue,
        kSettleAck,
        kSettleDeadLetter
    };

    struct RaftEntry {
        uint64_t index = 0;
        uint64_t term = 0;
        LogOp op = LogOp::kEnqueue;
        PipelineMessage msg;
    };

    struct Replica {
        int id = 0;
        bool alive = true;
        uint64_t term = 1;
        std::vector<RaftEntry> log;
        uint64_t commit_index = 0;
        uint64_t last_applied = 0;
        std::deque<PipelineMessage> ready;
        std::set<uint64_t> settled_seqs;
    };

    struct ConsumerSlot {
        std::string id;
        size_t prefetch = 0;
        uint64_t next_tag = 1;
        std::map<uint64_t, PipelineMessage> unacked;
        size_t peak_unacked = 0;
        size_t delivered = 0;
        size_t acked = 0;
    };

    bool matchTopic(std::string_view pattern, std::string_view key) const;
    bool appendAndCommitToMajority(LogOp op, const PipelineMessage& msg);
    void applyCommitted(Replica& r);
    void syncReplica(Replica& follower, const Replica& leader);
    bool electNewLeader();

    int delivery_limit_ = 2;
    std::vector<std::string> topic_bindings_;
    std::vector<Replica> replicas_;
    int leader_id_ = 0;

    std::vector<ConsumerSlot> consumers_;
    size_t rr_cursor_ = 0;
    uint64_t next_pub_seq_ = 1;
    uint64_t next_broker_seq_ = 1;
    std::vector<PipelineMessage> in_doubt_;
    std::vector<PipelineMessage> returned_;
    std::vector<DeadLetterItem> dlq_;
};
