// sim_engine.hpp
//
// Day 51 确定性事件循环引擎与可编程故障网络。

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <queue>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"

namespace archdesign {

class SimEngine {
public:
    explicit SimEngine(std::uint64_t seed);

    Ms now_ms() const { return now_ms_; }
    std::uint64_t seed() const { return seed_; }
    std::size_t pending_events() const { return queue_.size(); }

    void schedule_at(Ms fire_ms, std::function<void()> task);
    void schedule_after(Ms delay_ms, std::function<void()> task);

    std::size_t run_until(Ms limit_ms);
    std::size_t run_all();

    std::uint64_t rand_u64();
    std::int64_t rand_range(std::int64_t lo, std::int64_t hi);
    double rand_unit();

private:
    struct Event {
        Ms fire_ms = 0;
        std::uint64_t seq = 0;
        std::function<void()> task;

        bool operator>(const Event& other) const {
            if (fire_ms != other.fire_ms) return fire_ms > other.fire_ms;
            return seq > other.seq;
        }
    };

    std::uint64_t seed_ = 0;
    Ms now_ms_ = 0;
    std::uint64_t next_seq_ = 0;
    std::mt19937_64 rng_;
    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> queue_;
};

class SimNetwork {
public:
    using Handler = std::function<void(NodeId from, const std::string& payload)>;

    SimNetwork(SimEngine& engine, NetConfig config = {});

    void set_config(const NetConfig& config) { config_ = config; }
    void register_node(NodeId id, Handler handler);

    // 单向阻断：支持非对称网络分区。
    void block(NodeId from, NodeId to);
    void unblock(NodeId from, NodeId to);
    void isolate(NodeId node, const std::vector<NodeId>& peers);
    void heal_all();
    bool is_blocked(NodeId from, NodeId to) const;

    void send(NodeId from, NodeId to, const std::string& payload);

    std::size_t sent_count() const { return sent_count_; }
    std::size_t delivered_count() const { return delivered_count_; }
    std::size_t dropped_count() const { return dropped_count_; }
    std::size_t duplicated_count() const { return duplicated_count_; }
    std::size_t blocked_count() const { return blocked_count_; }

private:
    void schedule_delivery(NodeId from, NodeId to, std::string payload);

    SimEngine& engine_;
    NetConfig config_;
    std::map<NodeId, Handler> handlers_;
    std::set<std::pair<NodeId, NodeId>> blocked_;
    std::size_t sent_count_ = 0;
    std::size_t delivered_count_ = 0;
    std::size_t dropped_count_ = 0;
    std::size_t duplicated_count_ = 0;
    std::size_t blocked_count_ = 0;
};

}  // namespace archdesign
