// store.hpp
//
// 模拟业务库：orders + transactional outbox + consumer inbox(dedup)。
//
// create_order 在“同一个事务”里写订单和 outbox；apply 在“同一个事务”里
// 写业务投影和 inbox。真实系统用本地事务/唯一索引实现，这里用单方法模拟原子性。

#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Store {
public:
    bool create_order(const std::string& order_id, int amount, const std::string& message_id,
                      const std::string& payload, i64 now_ms);
    bool mark_published(const std::string& message_id);
    std::vector<OutboxRow> unpublished() const;

    // 返回 true=首次应用，false=重复消息（inbox 命中）。
    bool apply(const std::string& order_id, const std::string& message_id, int amount);

    bool order_exists(const std::string& order_id) const;
    bool inbox_contains(const std::string& message_id) const;
    int projection(const std::string& order_id) const;
    int order_amount(const std::string& order_id) const;

    std::size_t order_count() const;
    std::size_t outbox_count() const;
    std::size_t inbox_count() const;
    std::size_t published_count() const;
    const std::vector<std::string>& applied_ids() const;

private:
    struct Order {
        int amount = 0;
        int projection = 0;
    };

    std::map<std::string, Order> orders_;
    std::map<std::string, OutboxRow> outbox_;
    std::set<std::string> inbox_;
    std::vector<std::string> applied_ids_;
};

}  // namespace archdesign
