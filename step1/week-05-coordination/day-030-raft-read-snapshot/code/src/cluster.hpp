// cluster.hpp
//
// 确定性 Raft 集群：支持动态添加节点（learner/扩缩容）、快照下发、ReadIndex 与 LeaseRead。

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include "raft_node.hpp"

namespace archdesign {

class RaftCluster {
public:
    explicit RaftCluster(int node_count, int base_timeout = 10, int lease_duration = 5);

    void add_node(NodeId id, ClusterConfig initial_config, int timeout);

    void tick();
    bool run_until_leader(int max_ticks = 50);
    NodeId leader() const;
    int leader_count() const;
    bool propose(const std::string& command);

    ReadResult read_index(NodeId target, const std::string& key);
    ReadResult lease_read(NodeId target, const std::string& key);

    void disconnect(NodeId a, NodeId b);
    void reconnect(NodeId a, NodeId b);
    void isolate(NodeId node);
    void reconnect_all();
    bool connected(NodeId a, NodeId b) const;

    RaftNode& node(NodeId id);
    const RaftNode& node(NodeId id) const;
    bool has_node(NodeId id) const;
    int size() const;
    Tick current_tick() const;
    std::uint64_t read_rpc_count() const;
    std::uint64_t snapshot_rpc_count() const;
    void reset_counters();

private:
    bool is_disconnected(NodeId a, NodeId b) const;

    std::map<NodeId, std::unique_ptr<RaftNode>> nodes_;
    std::set<std::pair<NodeId, NodeId>> disconnected_;
    int lease_duration_;
    Tick current_tick_ = 0;
    std::uint64_t read_rpc_count_ = 0;
    std::uint64_t snapshot_rpc_count_ = 0;
};

}  // namespace archdesign
