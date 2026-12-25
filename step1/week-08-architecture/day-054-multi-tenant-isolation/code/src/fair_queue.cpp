// fair_queue.cpp
//
// Day 54 加权赤字轮询公平队列实现。

#include "fair_queue.hpp"

#include <algorithm>
#include <limits>

namespace archdesign {

WeightedFairQueue::WeightedFairQueue(int base_quantum)
    : base_quantum_(std::max(1, base_quantum)) {}

WeightedFairQueue::TenantQueue& WeightedFairQueue::ensure_tenant(const TenantId& tenant) {
    return tenants_[tenant];
}

void WeightedFairQueue::register_tenant(const TenantId& tenant, int weight,
                                        std::size_t max_depth) {
    auto& q = ensure_tenant(tenant);
    q.weight = std::max(1, weight);
    q.max_depth = std::max<std::size_t>(1, max_depth);
}

bool WeightedFairQueue::enqueue(const QueuePacket& packet) {
    auto& q = ensure_tenant(packet.tenant);
    if (q.packets.size() >= q.max_depth) {
        ++q.dropped;
        return false;
    }
    QueuePacket p = packet;
    p.cost = std::max(1, p.cost);
    q.packets.push_back(std::move(p));
    ++total_depth_;
    if (!q.in_active) {
        q.in_active = true;
        active_.push_back(packet.tenant);
    }
    return true;
}

std::optional<QueuePacket> WeightedFairQueue::dequeue() {
    if (total_depth_ == 0) {
        return std::nullopt;
    }

    // 标准 DRR：同一租户在本轮内连续出队，直到队列为空或队头代价超过剩余赤字。
    while (has_head_ || !active_.empty()) {
        if (has_head_) {
            auto& q = tenants_.at(active_head_);
            if (q.packets.empty()) {
                q.deficit = 0;
                q.in_active = false;
                has_head_ = false;
                continue;
            }
            if (q.packets.front().cost <= q.deficit) {
                QueuePacket pkt = std::move(q.packets.front());
                q.packets.pop_front();
                q.deficit -= pkt.cost;
                --total_depth_;
                if (q.packets.empty()) {
                    // 空闲租户清零赤字，防止空闲积攒带宽导致后续突发饿死邻居。
                    q.deficit = 0;
                    q.in_active = false;
                    has_head_ = false;
                }
                return pkt;
            }
            active_.push_back(std::move(active_head_));
            has_head_ = false;
        }

        const std::size_t pass_size = active_.size();
        for (std::size_t i = 0; i < pass_size; ++i) {
            TenantId id = std::move(active_.front());
            active_.pop_front();
            auto& q = tenants_.at(id);
            if (q.packets.empty()) {
                q.deficit = 0;
                q.in_active = false;
                continue;
            }

            q.deficit += base_quantum_ * q.weight;
            if (q.packets.front().cost <= q.deficit) {
                QueuePacket pkt = std::move(q.packets.front());
                q.packets.pop_front();
                q.deficit -= pkt.cost;
                --total_depth_;
                if (q.packets.empty()) {
                    q.deficit = 0;
                    q.in_active = false;
                } else {
                    active_head_ = std::move(id);
                    has_head_ = true;
                }
                return pkt;
            }
            active_.push_back(std::move(id));
        }

        // 本轮无任何包出队，快进最少所需轮数以避免大包场景下自旋。
        int min_rounds = std::numeric_limits<int>::max();
        for (const auto& id : active_) {
            const auto& q = tenants_.at(id);
            if (q.packets.empty()) continue;
            const int step = base_quantum_ * q.weight;
            const int needed = q.packets.front().cost - q.deficit;
            if (needed <= 0) {
                min_rounds = 0;
                break;
            }
            const int rounds = (needed + step - 1) / step;
            min_rounds = std::min(min_rounds, rounds);
        }
        if (min_rounds > 1 && min_rounds < std::numeric_limits<int>::max()) {
            const int extra = min_rounds - 1;
            for (const auto& id : active_) {
                auto& q = tenants_.at(id);
                q.deficit += extra * base_quantum_ * q.weight;
            }
        }
    }
    return std::nullopt;
}

std::size_t WeightedFairQueue::queue_depth(const TenantId& tenant) const {
    auto it = tenants_.find(tenant);
    return it == tenants_.end() ? 0 : it->second.packets.size();
}

std::size_t WeightedFairQueue::dropped_count(const TenantId& tenant) const {
    auto it = tenants_.find(tenant);
    return it == tenants_.end() ? 0 : it->second.dropped;
}

int WeightedFairQueue::deficit_of(const TenantId& tenant) const {
    auto it = tenants_.find(tenant);
    return it == tenants_.end() ? 0 : it->second.deficit;
}

}  // namespace archdesign
