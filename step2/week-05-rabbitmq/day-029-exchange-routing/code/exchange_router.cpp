#include "exchange_router.hpp"

namespace {

std::vector<std::string_view> splitWords(std::string_view s)
{
    std::vector<std::string_view> parts;
    if (s.empty()) {
        return parts;
    }
    size_t start = 0;
    while (true) {
        const size_t dot = s.find('.', start);
        if (dot == std::string_view::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, dot - start));
        start = dot + 1;
    }
    return parts;
}

}  // namespace

const char* exchangeTypeName(ExchangeType t)
{
    switch (t) {
    case ExchangeType::kDirect:
        return "direct";
    case ExchangeType::kTopic:
        return "topic";
    case ExchangeType::kFanout:
        return "fanout";
    }
    return "unknown";
}

bool matchTopicPattern(std::string_view pattern, std::string_view routing_key)
{
    const auto p = splitWords(pattern);
    const auto k = splitWords(routing_key);

    constexpr size_t kNpos = static_cast<size_t>(-1);
    size_t pi = 0;
    size_t ki = 0;
    size_t hash_pi = kNpos;
    size_t hash_ki = 0;

    while (ki < k.size()) {
        if (pi < p.size() && (p[pi] == "*" || p[pi] == k[ki])) {
            ++pi;
            ++ki;
        } else if (pi < p.size() && p[pi] == "#") {
            hash_pi = pi++;
            hash_ki = ki;
        } else if (hash_pi != kNpos) {
            pi = hash_pi + 1;
            ki = ++hash_ki;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == "#") {
        ++pi;
    }
    return pi == p.size();
}

void BrokerRouter::declareExchange(std::string name,
                                   ExchangeType type,
                                   std::string alternate_exchange)
{
    exchanges_.insert_or_assign(std::move(name),
                                ExchangeEntry{type, std::move(alternate_exchange), {}});
}

void BrokerRouter::declareQueue(std::string name)
{
    queues_.try_emplace(std::move(name));
}

bool BrokerRouter::bindQueue(const std::string& exchange_name,
                             const std::string& queue_name,
                             std::string binding_key)
{
    if (exchanges_.find(exchange_name) == exchanges_.end() ||
        queues_.find(queue_name) == queues_.end()) {
        return false;
    }
    exchanges_[exchange_name].bindings.push_back(Binding{queue_name, std::move(binding_key)});
    return true;
}

std::vector<std::string> BrokerRouter::matchExchange(const ExchangeEntry& ex,
                                                     std::string_view routing_key) const
{
    std::vector<std::string> unique_queues;
    std::set<std::string> seen;

    // 对齐 rabbit_router.erl：即使同一队列上有多个 binding 同时命中，每条 publish 也只投递一份副本。
    for (const auto& b : ex.bindings) {
        bool hit = false;
        switch (ex.type) {
        case ExchangeType::kDirect:
            hit = (b.binding_key == routing_key);
            break;
        case ExchangeType::kTopic:
            hit = matchTopicPattern(b.binding_key, routing_key);
            break;
        case ExchangeType::kFanout:
            hit = true;
            break;
        }
        if (hit && seen.insert(b.queue_name).second) {
            unique_queues.push_back(b.queue_name);
        }
    }
    return unique_queues;
}

PublishReport BrokerRouter::publish(const std::string& exchange_name,
                                    const std::string& routing_key,
                                    const std::string& payload,
                                    bool mandatory)
{
    PublishReport report;
    auto ex_it = exchanges_.find(exchange_name);
    if (ex_it == exchanges_.end()) {
        report.exchange_found = false;
        return report;
    }

    std::vector<std::string> targets = matchExchange(ex_it->second, routing_key);
    std::string deliver_exchange = exchange_name;

    // 未命中主 Exchange 时检查 Alternate Exchange（AE），带环路保护。
    if (targets.empty() && !ex_it->second.alternate_exchange.empty()) {
        std::set<std::string> visited{exchange_name};
        std::string ae_name = ex_it->second.alternate_exchange;
        while (!ae_name.empty() && visited.insert(ae_name).second) {
            auto ae_it = exchanges_.find(ae_name);
            if (ae_it == exchanges_.end()) {
                break;
            }
            targets = matchExchange(ae_it->second, routing_key);
            if (!targets.empty()) {
                report.routed_via_ae = true;
                deliver_exchange = ae_name;
                break;
            }
            ae_name = ae_it->second.alternate_exchange;
        }
    }

    if (targets.empty()) {
        if (mandatory) {
            report.returned_to_publisher = true;
            returned_messages_.push_back(RoutedMessage{exchange_name, routing_key, payload});
        } else {
            report.dropped_silently = true;
        }
        return report;
    }

    for (const auto& q : targets) {
        queues_[q].push_back(RoutedMessage{deliver_exchange, routing_key, payload});
    }
    report.matched_queues = std::move(targets);
    return report;
}

std::vector<RoutedMessage> BrokerRouter::drainQueue(const std::string& queue_name)
{
    auto it = queues_.find(queue_name);
    if (it == queues_.end()) {
        return {};
    }
    std::vector<RoutedMessage> out(it->second.begin(), it->second.end());
    it->second.clear();
    return out;
}

size_t BrokerRouter::queueDepth(const std::string& queue_name) const
{
    auto it = queues_.find(queue_name);
    return (it == queues_.end()) ? 0 : it->second.size();
}
