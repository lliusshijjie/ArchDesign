// cluster.hpp
//
// 确定性 Raft 集群：tick 驱动选举/心跳/复制；disconnect 模拟网络分区。
// 没有真实时钟/线程，超时用 tick 次数表示，便于测试。

#pragma once

#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "raft_node.hpp"

namespace archdesign {

class RaftCluster {
public:
    explicit RaftCluster(int node_count, int base_timeout = 10);

    void tick();
    bool run_until_leader(int max_ticks = 50);
    NodeId leader() const;
    int leader_count() const;
    bool propose(const std::string& command);

    void disconnect(NodeId a, NodeId b);
    void reconnect(NodeId a, NodeId b);
    void isolate(NodeId node);
    void reconnect_all();
    bool connected(NodeId a, NodeId b) const;

    RaftNode& node(NodeId id);
    const RaftNode& node(NodeId id) const;
    int size() const;

private:
    bool is_disconnected(NodeId a, NodeId b) const;

    std::vector<std::unique_ptr<RaftNode>> nodes_;
    std::set<std::pair<NodeId, NodeId>> disconnected_;
};

}  // namespace archdesign
