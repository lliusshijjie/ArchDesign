#include "ack_broker.hpp"

void AckQueueBroker::enqueue(const std::string& msg_id, const std::string& account, int64_t amount)
{
    ready_.push_back(QueueItem{msg_id, account, amount, false, 0});
}

bool AckQueueBroker::deliver(const std::string& consumer_id, bool auto_ack, Delivery& out_delivery)
{
    if (ready_.empty()) {
        return false;
    }
    QueueItem item = std::move(ready_.front());
    ready_.pop_front();
    ++item.delivery_count;

    auto& cs = consumers_[consumer_id];
    const uint64_t tag = cs.next_tag++;
    out_delivery = Delivery{tag, item};

    if (auto_ack) {
        // auto_ack 在投递瞬间就认为已消费，崩溃不会触发重投（最多一次）。
        acked_ids_.push_back(item.msg_id);
    } else {
        cs.unacked.insert_or_assign(tag, std::move(item));
    }
    return true;
}

bool AckQueueBroker::ack(const std::string& consumer_id, uint64_t delivery_tag, bool multiple)
{
    auto cit = consumers_.find(consumer_id);
    if (cit == consumers_.end()) {
        return false;
    }
    auto& unacked = cit->second.unacked;
    if (!multiple) {
        auto it = unacked.find(delivery_tag);
        if (it == unacked.end()) {
            return false;
        }
        acked_ids_.push_back(it->second.msg_id);
        unacked.erase(it);
        return true;
    }

    size_t count = 0;
    auto it = unacked.begin();
    while (it != unacked.end() && it->first <= delivery_tag) {
        acked_ids_.push_back(it->second.msg_id);
        it = unacked.erase(it);
        ++count;
    }
    return count > 0;
}

bool AckQueueBroker::nack(const std::string& consumer_id, uint64_t delivery_tag, bool requeue)
{
    auto cit = consumers_.find(consumer_id);
    if (cit == consumers_.end()) {
        return false;
    }
    auto& unacked = cit->second.unacked;
    auto it = unacked.find(delivery_tag);
    if (it == unacked.end()) {
        return false;
    }
    QueueItem item = std::move(it->second);
    unacked.erase(it);
    if (requeue) {
        item.redelivered = true;
        ready_.push_front(std::move(item));
    } else {
        discarded_ids_.push_back(item.msg_id);
    }
    return true;
}

size_t AckQueueBroker::disconnectConsumer(const std::string& consumer_id)
{
    auto cit = consumers_.find(consumer_id);
    if (cit == consumers_.end()) {
        return 0;
    }
    auto& unacked = cit->second.unacked;
    const size_t n = unacked.size();
    // 逆序插回队首，使重新投递顺序与原投递标签顺序一致。
    for (auto it = unacked.rbegin(); it != unacked.rend(); ++it) {
        QueueItem item = std::move(it->second);
        item.redelivered = true;
        ready_.push_front(std::move(item));
    }
    unacked.clear();
    return n;
}

size_t AckQueueBroker::unackedCount(const std::string& consumer_id) const
{
    auto cit = consumers_.find(consumer_id);
    return (cit == consumers_.end()) ? 0 : cit->second.unacked.size();
}

size_t AckQueueBroker::totalUnackedCount() const
{
    size_t total = 0;
    for (const auto& [cid, st] : consumers_) {
        (void)cid;
        total += st.unacked.size();
    }
    return total;
}

AccountLedger::AccountLedger(bool enable_idempotency)
    : enable_idempotency_(enable_idempotency) {}

bool AccountLedger::applyCredit(const std::string& msg_id, const std::string& account, int64_t amount)
{
    if (enable_idempotency_ && !processed_ids_.insert(msg_id).second) {
        ++deduplicated_skips_;
        return false;
    }
    balances_[account] += amount;
    ++applied_writes_;
    return true;
}

int64_t AccountLedger::balance(const std::string& account) const
{
    auto it = balances_.find(account);
    return (it == balances_.end()) ? 0 : it->second;
}
