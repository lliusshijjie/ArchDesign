#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>

struct QueueItem {
    std::string msg_id;
    std::string account;
    int64_t amount = 0;
    bool redelivered = false;
    int delivery_count = 0;
};

struct Delivery {
    uint64_t delivery_tag = 0;
    QueueItem item;
};

// 模拟消费者通道手动 ACK、NACK 与断连重投状态机（对应 rabbit_channel.erl / rabbit_fifo.erl）。
class AckQueueBroker {
public:
    void enqueue(const std::string& msg_id, const std::string& account, int64_t amount);

    bool deliver(const std::string& consumer_id, bool auto_ack, Delivery& out_delivery);
    bool ack(const std::string& consumer_id, uint64_t delivery_tag, bool multiple = false);
    bool nack(const std::string& consumer_id, uint64_t delivery_tag, bool requeue);

    // 消费者崩溃/断连：将其名下全部未 ACK 消息按 redelivered=true 放回就绪队列。
    size_t disconnectConsumer(const std::string& consumer_id);

    size_t readyCount() const { return ready_.size(); }
    size_t unackedCount(const std::string& consumer_id) const;
    size_t totalUnackedCount() const;
    size_t ackedCount() const { return acked_ids_.size(); }
    size_t discardedCount() const { return discarded_ids_.size(); }

private:
    struct ConsumerState {
        uint64_t next_tag = 1;
        std::map<uint64_t, QueueItem> unacked;
    };

    std::deque<QueueItem> ready_;
    std::map<std::string, ConsumerState> consumers_;
    std::vector<std::string> acked_ids_;
    std::vector<std::string> discarded_ids_;
};

// 业务账户账本：对比“无幂等保护”与“基于 msg_id 幂等去重表”在重投时的结果差异。
class AccountLedger {
public:
    explicit AccountLedger(bool enable_idempotency);

    bool applyCredit(const std::string& msg_id, const std::string& account, int64_t amount);
    int64_t balance(const std::string& account) const;
    size_t appliedWrites() const { return applied_writes_; }
    size_t deduplicatedSkips() const { return deduplicated_skips_; }

private:
    bool enable_idempotency_ = true;
    std::set<std::string> processed_ids_;
    std::map<std::string, int64_t> balances_;
    size_t applied_writes_ = 0;
    size_t deduplicated_skips_ = 0;
};
