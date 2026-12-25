// zab_cluster.hpp
//
// 确定性 ZAB 集群：FastLeaderElection、Epoch Fencing、TRUNC/DIFF 恢复与原子广播。

#pragma once

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "data_tree.hpp"
#include "session_manager.hpp"

namespace archdesign {

class ZabNode {
public:
    explicit ZabNode(NodeId id);

    bool receive_proposal(std::uint32_t leader_epoch, const Proposal& prop);
    void receive_commit(Zxid zxid);
    void sync_trunc_and_diff(std::uint32_t new_epoch, Zxid leader_committed_zxid,
                             const std::vector<Proposal>& leader_history,
                             const DataTreeSnapshot& leader_snap, bool use_snap);

    NodeId id() const;
    ZabRole role() const;
    std::uint32_t epoch() const;
    Zxid last_zxid() const;
    Zxid committed_zxid() const;
    const std::vector<Proposal>& history() const;
    DataTree& tree();
    const DataTree& tree() const;

    void set_role(ZabRole role);
    void set_epoch(std::uint32_t epoch);
    void inject_uncommitted(const Proposal& prop);
    void append_leader_proposal(const Proposal& prop);
    void mark_leader_committed(Zxid zxid);
    void commit_up_to(Zxid zxid);

private:
    NodeId id_;
    ZabRole role_ = ZabRole::Looking;
    std::uint32_t epoch_ = 0;
    Zxid last_zxid_ = 0;
    Zxid committed_zxid_ = 0;
    std::size_t applied_count_ = 0;
    std::vector<Proposal> history_;
    DataTree tree_;
};

class ZabCluster {
public:
    explicit ZabCluster(int node_count);

    // 选主并执行恢复阶段（TRUNC + DIFF/SNAP）。
    bool elect_leader();
    NodeId leader() const;
    int size() const;

    void disconnect(NodeId a, NodeId b);
    void reconnect(NodeId a, NodeId b);
    void isolate(NodeId node_id);
    void reconnect_all();
    bool connected(NodeId a, NodeId b) const;

    // 底层 ZAB 广播。
    ZkResult propose_txn(const Txn& txn);
    void inject_uncommitted(NodeId node_id, const Proposal& prop);

    // 会话与客户端操作接口。
    SessionId open_session(Ms timeout_ms, Ms now_ms);
    bool heartbeat(SessionId session_id, Ms now_ms);
    std::vector<SessionId> advance_time(Ms now_ms);
    bool close_session(SessionId session_id);

    ZkResult create(SessionId session_id, const std::string& path, const std::string& data,
                    CreateMode mode = CreateMode::Persistent);
    ZkResult set_data(const std::string& path, const std::string& data,
                      std::int32_t expected_version = -1);
    ZkResult del(const std::string& path, std::int32_t expected_version = -1);

    ZkResult get_data(const std::string& path, WatcherId watch_id = 0);
    ZkResult exists(const std::string& path, WatcherId watch_id = 0);
    std::pair<ZkError, std::vector<std::string>> get_children(const std::string& path,
                                                              WatcherId watch_id = 0);
    std::vector<WatchEvent> poll_watches(WatcherId watcher_id);

    ZabNode& node(NodeId id);
    const ZabNode& node(NodeId id) const;
    std::uint64_t trunc_count() const;
    std::uint64_t diff_count() const;

private:
    int quorum() const;
    std::vector<NodeId> largest_connected_component() const;
    bool is_disconnected(NodeId a, NodeId b) const;
    void sync_follower(ZabNode& leader_node, ZabNode& follower);

    std::vector<std::unique_ptr<ZabNode>> nodes_;
    std::set<std::pair<NodeId, NodeId>> disconnected_;
    SessionManager sessions_;
    NodeId leader_id_ = -1;
    std::uint32_t next_counter_ = 1;
    std::uint64_t trunc_count_ = 0;
    std::uint64_t diff_count_ = 0;
};

}  // namespace archdesign
