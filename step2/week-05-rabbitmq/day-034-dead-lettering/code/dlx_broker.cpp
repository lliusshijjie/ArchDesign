#include "dlx_broker.hpp"

void DlxBroker::declareExchange(const std::string& name)
{
    exchanges_.try_emplace(name);
}

void DlxBroker::declareQueue(const std::string& name, QueuePolicy policy)
{
    queues_.insert_or_assign(name, QueueEntry{std::move(policy), {}});
}

void DlxBroker::bindQueue(const std::string& exchange,
                          const std::string& queue,
                          const std::string& key)
{
    exchanges_[exchange].push_back(Binding{queue, key});
}

bool DlxBroker::publish(const std::string& exchange,
                        const std::string& routing_key,
                        const std::string& msg_id,
                        const std::string& payload,
                        int64_t now_ms)
{
    auto ex_it = exchanges_.find(exchange);
    if (ex_it == exchanges_.end()) {
        return false;
    }
    bool routed = false;
    for (const auto& b : ex_it->second) {
        if (b.key == routing_key || b.key == "#") {
            auto q_it = queues_.find(b.queue);
            if (q_it != queues_.end()) {
                q_it->second.ready.push_back(DlxMessage{
                    msg_id, exchange, routing_key, payload, now_ms, 0, {}});
                routed = true;
            }
        }
    }
    return routed;
}

bool DlxBroker::deliver(const std::string& queue_name, DlxDelivery& out_delivery)
{
    auto q_it = queues_.find(queue_name);
    if (q_it == queues_.end() || q_it->second.ready.empty()) {
        return false;
    }
    DlxMessage msg = std::move(q_it->second.ready.front());
    q_it->second.ready.pop_front();
    ++msg.delivery_count;

    const uint64_t tag = next_tag_++;
    out_delivery = DlxDelivery{tag, queue_name, std::move(msg)};
    unacked_.insert_or_assign(tag, out_delivery);
    return true;
}

bool DlxBroker::ack(uint64_t tag)
{
    auto it = unacked_.find(tag);
    if (it == unacked_.end()) {
        return false;
    }
    acked_ids_.push_back(it->second.msg.msg_id);
    unacked_.erase(it);
    return true;
}

bool DlxBroker::nack(uint64_t tag, bool requeue, int64_t now_ms)
{
    auto it = unacked_.find(tag);
    if (it == unacked_.end()) {
        return false;
    }
    const std::string source_queue = it->second.queue_name;
    DlxMessage msg = std::move(it->second.msg);
    unacked_.erase(it);

    auto q_it = queues_.find(source_queue);
    if (q_it == queues_.end()) {
        return false;
    }
    const QueuePolicy& policy = q_it->second.policy;

    if (!requeue) {
        deadLetter(std::move(msg), source_queue, "rejected", now_ms);
        return true;
    }

    // 对齐 rabbit_fifo.erl x-delivery-limit：一旦失败次数达到上限，停止重回原队列，直接转入 DLX。
    if (policy.delivery_limit > 0 && msg.delivery_count >= policy.delivery_limit) {
        deadLetter(std::move(msg), source_queue, "delivery_limit", now_ms);
        return true;
    }

    q_it->second.ready.push_front(std::move(msg));
    return true;
}

size_t DlxBroker::expireMessages(const std::string& queue_name, int64_t now_ms)
{
    auto q_it = queues_.find(queue_name);
    if (q_it == queues_.end() || q_it->second.policy.message_ttl_ms <= 0) {
        return 0;
    }
    const int64_t ttl = q_it->second.policy.message_ttl_ms;
    size_t expired = 0;
    while (!q_it->second.ready.empty()) {
        const DlxMessage& head = q_it->second.ready.front();
        if (now_ms - head.enqueued_at_ms < ttl) {
            break;
        }
        DlxMessage m = std::move(q_it->second.ready.front());
        q_it->second.ready.pop_front();
        deadLetter(std::move(m), queue_name, "expired", now_ms);
        ++expired;
    }
    return expired;
}

void DlxBroker::recordXDeath(DlxMessage& msg,
                             const std::string& queue,
                             const std::string& reason)
{
    for (auto& r : msg.x_death) {
        if (r.queue == queue && r.reason == reason) {
            ++r.count;
            return;
        }
    }
    msg.x_death.push_back(XDeathRecord{queue, reason, 1, msg.exchange, msg.routing_key});
}

void DlxBroker::deadLetter(DlxMessage msg,
                           const std::string& source_queue,
                           const std::string& reason,
                           int64_t now_ms)
{
    const QueuePolicy& policy = queues_.at(source_queue).policy;
    if (policy.dlx_exchange.empty()) {
        ++dropped_without_dlx_;
        return;
    }

    auto ex_it = exchanges_.find(policy.dlx_exchange);
    if (ex_it == exchanges_.end()) {
        ++dropped_without_dlx_;
        return;
    }

    const std::string next_key = policy.dlx_routing_key.empty() ? msg.routing_key : policy.dlx_routing_key;
    recordXDeath(msg, source_queue, reason);

    // 对齐 rabbit_dead_letter.erl 循环保护：若自动死信（非 rejected）再次路由回已经在 x-death 里的队列，直接丢弃断环。
    const bool automatic_reason = (reason != "rejected");
    for (const auto& b : ex_it->second) {
        if (b.key != next_key && b.key != "#") {
            continue;
        }
        auto target_it = queues_.find(b.queue);
        if (target_it == queues_.end()) {
            continue;
        }
        if (automatic_reason) {
            bool already_visited_auto = false;
            for (const auto& xd : msg.x_death) {
                if (xd.queue == b.queue && xd.reason != "rejected") {
                    already_visited_auto = true;
                    break;
                }
            }
            if (already_visited_auto) {
                ++dlx_loop_drops_;
                continue;
            }
        }
        DlxMessage copy = msg;
        copy.exchange = policy.dlx_exchange;
        copy.routing_key = next_key;
        copy.enqueued_at_ms = now_ms;
        copy.delivery_count = 0;  // 新队列重新计算投递次数
        target_it->second.ready.push_back(std::move(copy));
    }
}

size_t DlxBroker::queueDepth(const std::string& queue_name) const
{
    auto it = queues_.find(queue_name);
    return (it == queues_.end()) ? 0 : it->second.ready.size();
}

std::vector<DlxMessage> DlxBroker::peekQueue(const std::string& queue_name) const
{
    auto it = queues_.find(queue_name);
    if (it == queues_.end()) {
        return {};
    }
    return std::vector<DlxMessage>(it->second.ready.begin(), it->second.ready.end());
}
