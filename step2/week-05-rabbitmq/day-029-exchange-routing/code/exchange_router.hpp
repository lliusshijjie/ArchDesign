#pragma once

#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

enum class ExchangeType {
    kDirect,
    kTopic,
    kFanout
};

const char* exchangeTypeName(ExchangeType t);

// AMQP 0-9-1 topic 匹配（对应 rabbit_exchange_type_topic.erl）：
// '.' 分隔单词；'*' 严格匹配 1 个单词；'#' 匹配 0 个或多个单词。
bool matchTopicPattern(std::string_view pattern, std::string_view routing_key);

struct Binding {
    std::string queue_name;
    std::string binding_key;
};

struct RoutedMessage {
    std::string exchange;
    std::string routing_key;
    std::string payload;
};

struct PublishReport {
    bool exchange_found = true;
    std::vector<std::string> matched_queues;
    bool routed_via_ae = false;
    bool returned_to_publisher = false;
    bool dropped_silently = false;
};

// 模拟 RabbitMQ Exchange -> Binding -> Queue 路由器（对应 rabbit_exchange.erl / rabbit_router.erl）。
class BrokerRouter {
public:
    void declareExchange(std::string name,
                         ExchangeType type,
                         std::string alternate_exchange = "");
    void declareQueue(std::string name);
    bool bindQueue(const std::string& exchange_name,
                   const std::string& queue_name,
                   std::string binding_key);

    PublishReport publish(const std::string& exchange_name,
                          const std::string& routing_key,
                          const std::string& payload,
                          bool mandatory = false);

    std::vector<RoutedMessage> drainQueue(const std::string& queue_name);
    size_t queueDepth(const std::string& queue_name) const;
    const std::vector<RoutedMessage>& returnedMessages() const { return returned_messages_; }

private:
    struct ExchangeEntry {
        ExchangeType type = ExchangeType::kDirect;
        std::string alternate_exchange;
        std::vector<Binding> bindings;
    };

    std::vector<std::string> matchExchange(const ExchangeEntry& ex,
                                           std::string_view routing_key) const;

    std::map<std::string, ExchangeEntry> exchanges_;
    std::map<std::string, std::deque<RoutedMessage>> queues_;
    std::vector<RoutedMessage> returned_messages_;
};
