// raft_node.hpp
//
// 支持 ReadIndex、LeaseRead、Snapshot/InstallSnapshot、Learner 与 Joint Consensus 的 Raft 节点。

#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "common.hpp"
#include "state_machine.hpp"

namespace archdesign {

class RaftNode {
public:
    RaftNode(NodeId id, ClusterConfig initial_config, int election_timeout, int lease_duration = 5);

    // 返回 true 表示本次 tick 触发了选举。
    bool tick();
    bool start_election();

    RequestVote make_request_vote() const;
    VoteResponse handle_request_vote(const RequestVote& request);

    AppendEntries make_append_entries(NodeId peer) const;
    AppendEntries make_heartbeat() const;
    AppendEntriesResponse handle_append_entries(const AppendEntries& request);

    InstallSnapshot make_install_snapshot() const;
    InstallSnapshotResponse handle_install_snapshot(const InstallSnapshot& request);

    void handle_vote_response(NodeId peer, const VoteResponse& response);
    void handle_append_response(NodeId peer, const AppendEntriesResponse& response);
    void handle_install_snapshot_response(NodeId peer, const InstallSnapshotResponse& response);

    bool propose(const std::string& command);
    bool propose_add_learner(NodeId learner_id);
    bool propose_config_change(const std::set<NodeId>& new_voters);

    // 推进状态机应用到 commit_index_。
    void apply_committed();

    // 快照与压缩。
    bool take_snapshot();
    bool needs_snapshot(NodeId peer) const;

    // 线性一致读支持。
    bool can_serve_read_index() const;
    ReadResult read_from_state_machine(const std::string& key, LogIndex read_index) const;
    void refresh_lease(Tick now_tick, const std::set<NodeId>& acked_peers);
    ReadResult lease_read(const std::string& key, Tick now_tick);

    // 状态查询。
    NodeId id() const;
    Role role() const;
    Term term() const;
    LogIndex commit_index() const;
    LogIndex last_applied() const;
    LogIndex last_log_index() const;
    Term last_log_term() const;
    LogIndex snapshot_index() const;
    Term snapshot_term() const;
    std::size_t log_entry_count() const;
    const ClusterConfig& config() const;
    std::optional<NodeId> leader_id() const;
    LogIndex match_index(NodeId peer) const;
    LogIndex next_index(NodeId peer) const;
    Tick lease_until_tick() const;
    bool has_committed_current_term() const;
    std::optional<std::string> get_kv(const std::string& key) const;
    const LogEntry& entry_at(LogIndex index) const;
    std::set<NodeId> replication_peers() const;

private:
    void become_follower(Term term);
    void become_leader();
    Term term_at(LogIndex index) const;
    bool is_log_up_to_date(Term last_term, LogIndex last_index) const;
    void update_commit_index();
    void maybe_finalize_config();
    void rebuild_config_from_log();
    void ensure_peer_progress(NodeId peer);
    void append_config_entry(const ClusterConfig& cfg);

    NodeId id_;
    ClusterConfig config_;
    ClusterConfig snapshot_config_;
    int election_timeout_;
    int lease_duration_;
    int election_elapsed_ = 0;
    Tick lease_until_tick_ = -1;

    Role role_ = Role::Follower;
    Term current_term_ = 0;
    std::optional<NodeId> voted_for_;
    std::optional<NodeId> leader_id_;

    // log_[0] 是哨兵条目，逻辑索引 == snapshot_index_。
    LogIndex snapshot_index_ = 0;
    Term snapshot_term_ = 0;
    std::vector<LogEntry> log_;
    LogIndex commit_index_ = 0;
    LogIndex last_applied_ = 0;
    KvStateMachine sm_;

    LogIndex pending_joint_index_ = 0;
    bool finalizing_new_config_ = false;
    LogIndex final_config_index_ = 0;

    std::map<NodeId, LogIndex> next_index_;
    std::map<NodeId, LogIndex> match_index_;
    std::set<NodeId> votes_;
};

}  // namespace archdesign
