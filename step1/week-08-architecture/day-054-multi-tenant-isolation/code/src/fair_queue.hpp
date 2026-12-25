// fair_queue.hpp
//
// Day 54 加权赤字轮询（Deficit Round Robin, DRR）公平队列与按租户队列隔离。

#pragma once

#include <deque>
#include <map>
#include <optional>
#include <string>

#include "common.hpp"

namespace archdesign {

class WeightedFairQueue {
public:
    explicit WeightedFairQueue(int base_quantum = 10);

    void register_tenant(const TenantId& tenant, int weight = 1, std::size_t max_depth = 1024);
    bool enqueue(const QueuePacket& packet);
    std::optional<QueuePacket> dequeue();

    std::size_t queue_depth(const TenantId& tenant) const;
    std::size_t total_depth() const { return total_depth_; }
    std::size_t dropped_count(const TenantId& tenant) const;
    int deficit_of(const TenantId& tenant) const;
    bool empty() const { return total_depth_ == 0; }

private:
    struct TenantQueue {
        int weight = 1;
        std::size_t max_depth = 1024;
        int deficit = 0;
        bool in_active = false;
        std::size_t dropped = 0;
        std::deque<QueuePacket> packets;
    };

    TenantQueue& ensure_tenant(const TenantId& tenant);

    int base_quantum_ = 10;
    std::map<TenantId, TenantQueue> tenants_;
    std::deque<TenantId> active_;
    std::string active_head_;
    bool has_head_ = false;
    std::size_t total_depth_ = 0;
};

}  // namespace archdesign
