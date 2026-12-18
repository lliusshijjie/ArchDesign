#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

struct XDeathRecord {
    std::string queue;
    std::string reason;  // "delivery_limit" / "rejected" / "expired"
    int count = 0;
    std::string exchange;
    std::string routing_key;
};

struct DlxMessage {
    std::string msg_id;
    std::string exchange;
    std::string routing_key;
    std::string payload;
    int64_t enqueued_at_ms = 0;
    int delivery_count = 0;
    std::vector<XDeathRecord> x_death;
};

struct QueuePolicy {
    int delivery_limit = 0;  // 0 表示不限制；>0 时第 delivery_limit 次失败后送入 DLX
    std::string dlx_exchange;
    std::string dlx_routing_key;  // 若为空则沿用原 routing_key
    int64_t message_ttl_ms = 0;   // 0 表示永不过期
};

struct DlxDelivery {
    uint64_t tag = 0;
    std::string queue_name;
    DlxMessage msg;
};

// 模拟 RabbitMQ DLX + Quorum delivery_limit + x-death 历史及循环保护（对应 rabbit_dead_letter.erl / rabbit_fifo.erl）。
class DlxBroker {
public:
    void declareExchange(const std::string& name);
    void declareQueue(const std::string& name, QueuePolicy policy = QueuePolicy{});
    void bindQueue(const std::string& exchange, const std::string& queue, const std::string& key);

    bool publish(const std::string& exchange,
                 const std::string& routing_key,
                 const std::string& msg_id,
                 const std::string& payload,
                 int64_t now_ms = 0);

    bool deliver(const std::string& queue_name, DlxDelivery& out_delivery);
    bool ack(uint64_t tag);
    bool nack(uint64_t tag, bool requeue, int64_t now_ms = 0);

    // 扫描队列头部已过期消息并自动死信（reason="expired"）。
    size_t expireMessages(const std::string& queue_name, int64_t now_ms);

    size_t queueDepth(const std::string& queue_name) const;
    std::vector<DlxMessage> peekQueue(const std::string& queue_name) const;
    size_t ackedCount() const { return acked_ids_.size(); }
    size_t droppedWithoutDlxCount() const { return dropped_without_dlx_; }
    size_t dlxLoopDropsCount() const { return dlx_loop_drops_; }

private:
    struct Binding {
        std::string queue;
        std::string key;
    };

    struct QueueEntry {
        QueuePolicy policy;
        std::deque<DlxMessage> ready;
    };

    void deadLetter(DlxMessage msg,
                    const std::string& source_queue,
                    const std::string& reason,
                    int64_t now_ms);
    static void recordXDeath(DlxMessage& msg,
                             const std::string& queue,
                             const std::string& reason);

    uint64_t next_tag_ = 1;
    std::map<std::string, std::vector<Binding>> exchanges_;
    std::map<std::string, QueueEntry> queues_;
    std::map<uint64_t, DlxDelivery> unacked_;
    std::vector<std::string> acked_ids_;
    size_t dropped_without_dlx_ = 0;
    size_t dlx_loop_drops_ = 0;
};
