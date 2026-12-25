// redlock.hpp
//
// Redlock 多节点模拟：支持注入节点宕机、网络延迟与时钟跳变（演示 Martin Kleppmann 批评）。

#pragma once

#include <set>
#include <string>
#include <vector>

#include "common.hpp"
#include "redis_lock.hpp"

namespace archdesign {

class RedlockCluster {
public:
    explicit RedlockCluster(int node_count = 5, double drift_factor = 0.01);

    LockResult acquire(const std::string& key, const std::string& owner, Ms ttl_ms,
                       Ms client_now_ms);
    void release(const std::string& key, const std::string& owner, Ms client_now_ms);

    void set_node_down(int idx, bool down);
    void set_node_latency(int idx, Ms latency_ms);
    void jump_clock(int idx, Ms delta_ms);

    std::set<std::string> active_holders(const std::string& key, Ms client_now_ms);

private:
    struct Node {
        RedisLockService redis;
        bool down = false;
        Ms latency_ms = 1;
        Ms clock_offset_ms = 0;
    };

    int quorum() const;

    double drift_factor_;
    std::vector<Node> nodes_;
};

}  // namespace archdesign
