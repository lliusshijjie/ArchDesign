// sim_engine.cpp
//
// Day 51 确定性事件循环引擎与模拟网络实现。

#include "sim_engine.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

SimEngine::SimEngine(std::uint64_t seed) : seed_(seed), rng_(seed) {}

void SimEngine::schedule_at(Ms fire_ms, std::function<void()> task) {
    const Ms actual = std::max(fire_ms, now_ms_);
    queue_.push(Event{actual, next_seq_++, std::move(task)});
}

void SimEngine::schedule_after(Ms delay_ms, std::function<void()> task) {
    const Ms d = std::max<Ms>(0, delay_ms);
    queue_.push(Event{now_ms_ + d, next_seq_++, std::move(task)});
}

std::size_t SimEngine::run_until(Ms limit_ms) {
    std::size_t executed = 0;
    while (!queue_.empty() && queue_.top().fire_ms <= limit_ms) {
        Event ev = std::move(const_cast<Event&>(queue_.top()));
        queue_.pop();
        now_ms_ = ev.fire_ms;
        if (ev.task) {
            ev.task();
        }
        ++executed;
    }
    if (limit_ms > now_ms_) {
        now_ms_ = limit_ms;
    }
    return executed;
}

std::size_t SimEngine::run_all() {
    std::size_t executed = 0;
    while (!queue_.empty()) {
        Event ev = std::move(const_cast<Event&>(queue_.top()));
        queue_.pop();
        now_ms_ = ev.fire_ms;
        if (ev.task) {
            ev.task();
        }
        ++executed;
    }
    return executed;
}

std::uint64_t SimEngine::rand_u64() {
    return rng_();
}

std::int64_t SimEngine::rand_range(std::int64_t lo, std::int64_t hi) {
    if (hi <= lo) {
        return lo;
    }
    const std::uint64_t span = static_cast<std::uint64_t>(hi - lo) + 1ULL;
    return lo + static_cast<std::int64_t>(rng_() % span);
}

double SimEngine::rand_unit() {
    // 使用固定位宽映射到 [0, 1)，避免平台浮点分布实现差异。
    return static_cast<double>(rng_() >> 11) * (1.0 / 9007199254740992.0);
}

SimNetwork::SimNetwork(SimEngine& engine, NetConfig config) : engine_(engine), config_(config) {}

void SimNetwork::register_node(NodeId id, Handler handler) {
    handlers_[id] = std::move(handler);
}

void SimNetwork::block(NodeId from, NodeId to) {
    blocked_.insert({from, to});
}

void SimNetwork::unblock(NodeId from, NodeId to) {
    blocked_.erase({from, to});
}

void SimNetwork::isolate(NodeId node, const std::vector<NodeId>& peers) {
    for (NodeId peer : peers) {
        if (peer == node) continue;
        block(node, peer);
        block(peer, node);
    }
}

void SimNetwork::heal_all() {
    blocked_.clear();
}

bool SimNetwork::is_blocked(NodeId from, NodeId to) const {
    return blocked_.count({from, to}) > 0;
}

void SimNetwork::send(NodeId from, NodeId to, const std::string& payload) {
    ++sent_count_;
    if (is_blocked(from, to)) {
        ++blocked_count_;
        return;
    }
    if (config_.drop_rate > 0.0 && engine_.rand_unit() < config_.drop_rate) {
        ++dropped_count_;
        return;
    }
    schedule_delivery(from, to, payload);
    if (config_.dup_rate > 0.0 && engine_.rand_unit() < config_.dup_rate) {
        ++duplicated_count_;
        schedule_delivery(from, to, payload);
    }
}

void SimNetwork::schedule_delivery(NodeId from, NodeId to, std::string payload) {
    const Ms delay = engine_.rand_range(config_.min_delay_ms, config_.max_delay_ms);
    engine_.schedule_after(delay, [this, from, to, msg = std::move(payload)]() {
        if (is_blocked(from, to)) {
            ++blocked_count_;
            return;
        }
        auto it = handlers_.find(to);
        if (it != handlers_.end() && it->second) {
            ++delivered_count_;
            it->second(from, msg);
        }
    });
}

}  // namespace archdesign
