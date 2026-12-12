#include "store.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

bool Store::create_order(const std::string& order_id, int amount, const std::string& message_id,
                         const std::string& payload, i64 now_ms) {
    if (orders_.count(order_id) != 0) return false;
    orders_[order_id] = Order{amount, 0};
    outbox_[message_id] = OutboxRow{message_id, order_id, payload, false, now_ms};
    return true;
}

bool Store::mark_published(const std::string& message_id) {
    auto it = outbox_.find(message_id);
    if (it == outbox_.end()) return false;
    it->second.published = true;
    return true;
}

std::vector<OutboxRow> Store::unpublished() const {
    std::vector<OutboxRow> out;
    for (const auto& [id, row] : outbox_) {
        (void)id;
        if (!row.published) out.push_back(row);
    }
    return out;
}

bool Store::apply(const std::string& order_id, const std::string& message_id, int amount) {
    if (inbox_.count(message_id) != 0) return false;
    auto it = orders_.find(order_id);
    if (it == orders_.end()) {
        // 业务投影找不到订单：交给重试/死信，不能当成“重复”直接 ack。
        throw std::runtime_error("order not found");
    }
    inbox_.insert(message_id);
    it->second.projection += amount;
    applied_ids_.push_back(message_id);
    return true;
}

bool Store::order_exists(const std::string& order_id) const {
    return orders_.count(order_id) != 0;
}

bool Store::inbox_contains(const std::string& message_id) const {
    return inbox_.count(message_id) != 0;
}

int Store::projection(const std::string& order_id) const {
    auto it = orders_.find(order_id);
    return it == orders_.end() ? 0 : it->second.projection;
}

int Store::order_amount(const std::string& order_id) const {
    auto it = orders_.find(order_id);
    return it == orders_.end() ? 0 : it->second.amount;
}

std::size_t Store::order_count() const { return orders_.size(); }

std::size_t Store::outbox_count() const { return outbox_.size(); }

std::size_t Store::inbox_count() const { return inbox_.size(); }

std::size_t Store::published_count() const {
    std::size_t count = 0;
    for (const auto& [id, row] : outbox_) {
        (void)id;
        if (row.published) ++count;
    }
    return count;
}

const std::vector<std::string>& Store::applied_ids() const { return applied_ids_; }

}  // namespace archdesign
