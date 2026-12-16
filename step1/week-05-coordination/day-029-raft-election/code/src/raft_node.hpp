// raft_node.hpp
//
// 单个 Raft 节点：term/voted_for/role、日志、commit_index、next/match。
// 不处理网络；RPC 由 RaftCluster 投递。

#pragma once

#include <map>
#include <optional>
#include <set>
#include <vector>

#include "common.hpp"

namespace archdesign {

class RaftNode {
public:
    RaftNode(NodeId id, int total_nodes, int election_timeout);

    // 返回 true 表示本次 tick 触发了选举。
    bool tick();
    bool start_election();

    RequestVote make_request_vote() const;
    VoteResponse handle_request_vote(const RequestVote& request);

    AppendEntries make_append_entries(NodeId peer) const;
    AppendEntriesResponse handle_append_entries(const AppendEntries& request);

    void handle_vote_response(NodeId peer, const VoteResponse& response);
    void handle_append_response(NodeId peer, const AppendEntriesResponse& response);

    bool propose(const std::string& command);

    NodeId id() const;
    Role role() const;
    Term term() const;
    LogIndex commit_index() const;
    LogIndex last_log_index() const;
    Term last_log_term() const;
    const std::vector<LogEntry>& log() const;
    std::optional<NodeId> leader_id() const;
    int election_elapsed() const;
    int election_timeout() const;
    LogIndex match_index(NodeId peer) const;

private:
    int quorum() const;
    void become_follower(Term term);
    void become_leader();
    Term term_at(LogIndex index) const;
    bool is_log_up_to_date(Term last_term, LogIndex last_index) const;
    void update_commit_index();
    void reset_election_timer();

    NodeId id_;
    int total_nodes_;
    int election_timeout_;
    int election_elapsed_ = 0;
    Role role_ = Role::Follower;
    Term current_term_ = 0;
    std::optional<NodeId> voted_for_;
    std::optional<NodeId> leader_id_;
    std::vector<LogEntry> log_;
    LogIndex commit_index_ = 0;
    std::map<NodeId, LogIndex> next_index_;
    std::map<NodeId, LogIndex> match_index_;
    std::set<NodeId> votes_;
};

}  // namespace archdesign
