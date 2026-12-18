#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

enum class PrefetchScope {
    kPerConsumer,      // global=false：每个消费者独立限额（RabbitMQ 默认）
    kPerChannelGlobal  // global=true：同通道所有消费者共享限额
};

struct ConsumerSnapshot {
    std::string consumer_id;
    std::string channel_id;
    size_t current_unacked = 0;
    size_t peak_unacked = 0;
    size_t total_delivered = 0;
    size_t total_acked = 0;
};

// 模拟 RabbitMQ basic.qos / rabbit_limiter.erl 的在途未确认配额控制。
class PrefetchBroker {
public:
    void setChannelQos(const std::string& channel_id,
                       size_t prefetch_count,
                       PrefetchScope scope);

    void registerConsumer(const std::string& consumer_id, const std::string& channel_id);
    void enqueue(const std::string& msg_id);

    // 按轮询尝试向仍有未确认配额的消费者推送就绪消息；返回本轮总派发条数。
    size_t dispatchAvailable();

    // 消费者弹出一条自己手里最早的未确认消息并 ACK，释放 1 个在途配额。
    bool ackOldest(const std::string& consumer_id, std::string& out_msg_id);

    size_t readyDepth() const { return ready_.size(); }
    size_t totalAcked() const { return total_acked_; }
    size_t channelUnacked(const std::string& channel_id) const;
    ConsumerSnapshot consumerStats(const std::string& consumer_id) const;

private:
    struct ChannelQos {
        size_t prefetch_count = 0;  // 0 表示无限制
        PrefetchScope scope = PrefetchScope::kPerConsumer;
        size_t unacked_total = 0;
    };

    struct ConsumerSlot {
        std::string id;
        std::string channel_id;
        std::deque<std::string> in_flight;
        size_t peak_unacked = 0;
        size_t total_delivered = 0;
        size_t total_acked = 0;
    };

    bool hasQuota(const ConsumerSlot& cs) const;

    std::deque<std::string> ready_;
    std::map<std::string, ChannelQos> channels_;
    std::vector<ConsumerSlot> consumers_;
    size_t rr_cursor_ = 0;
    size_t total_acked_ = 0;
};
