#include "raft_node.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

RaftNode::RaftNode(NodeId id, int total_nodes, int election_timeout)
    : id_(id), total_nodes_(std::max(1, total_nodes)),
      election_timeout_(std::max(1, election_timeout)) {
    log_.push_back(LogEntry{0, 0, ""});
}

bool RaftNode::tick() {
    if (role_ == Role::Leader) {
        election_elapsed_ = 0;
        return false;
    }
    ++election_elapsed_;
    if (election_elapsed_ < election_timeout_) return false;
    return start_election();
}

bool RaftNode::start_election() {
    role_ = Role::Candidate;
    ++current_term_;
    voted_for_ = id_;
    leader_id_.reset();
    votes_.clear();
    votes_.insert(id_);
    election_elapsed_ = 0;
    if (votes_.size() >= static_cast<std::size_t>(quorum())) become_leader();
    return true;
}

RequestVote RaftNode::make_request_vote() const {
    return RequestVote{current_term_, id_, last_log_index(), last_log_term()};
}

VoteResponse RaftNode::handle_request_vote(const RequestVote& request) {
    if (request.term < current_term_) return VoteResponse{current_term_, false};
    if (request.term > current_term_) become_follower(request.term);

    const bool already_voted = voted_for_.has_value() && *voted_for_ != request.candidate_id;
    const bool up_to_date = is_log_up_to_date(request.last_log_term, request.last_log_index);
    if (!already_voted && up_to_date) {
        voted_for_ = request.candidate_id;
        election_elapsed_ = 0;
        return VoteResponse{current_term_, true};
    }
    return VoteResponse{current_term_, false};
}

AppendEntries RaftNode::make_append_entries(NodeId peer) const {
    LogIndex next = last_log_index() + 1;
    auto it = next_index_.find(peer);
    if (it != next_index_.end()) next = it->second;
    next = std::max<LogIndex>(1, std::min(next, last_log_index() + 1));

    const LogIndex prev = next - 1;
    std::vector<LogEntry> entries;
    for (std::size_t i = static_cast<std::size_t>(next); i < log_.size(); ++i) {
        entries.push_back(log_[i]);
    }
    return AppendEntries{current_term_, id_, prev, term_at(prev), std::move(entries),
                         commit_index_};
}

AppendEntriesResponse RaftNode::handle_append_entries(const AppendEntries& request) {
    if (request.term < current_term_) return AppendEntriesResponse{current_term_, false, 0, 0};
    if (request.term > current_term_) become_follower(request.term);

    role_ = Role::Follower;
    leader_id_ = request.leader_id;
    election_elapsed_ = 0;

    if (request.prev_log_index > last_log_index()) {
        return AppendEntriesResponse{current_term_, false, last_log_index(), last_log_index() + 1};
    }
    if (term_at(request.prev_log_index) != request.prev_log_term) {
        return AppendEntriesResponse{current_term_, false, last_log_index(),
                                     request.prev_log_index};
    }

    for (const LogEntry& entry : request.entries) {
        if (entry.index <= last_log_index()) {
            if (term_at(entry.index) != entry.term) {
                log_.resize(static_cast<std::size_t>(entry.index));
            } else {
                continue;
            }
        }
        if (entry.index == static_cast<LogIndex>(log_.size())) log_.push_back(entry);
    }

    commit_index_ = std::min(request.leader_commit, last_log_index());
    return AppendEntriesResponse{current_term_, true, last_log_index(), 0};
}

void RaftNode::handle_vote_response(NodeId peer, const VoteResponse& response) {
    if (response.term > current_term_) {
        become_follower(response.term);
        return;
    }
    if (role_ != Role::Candidate || response.term != current_term_) return;
    if (!response.granted) return;
    votes_.insert(peer);
    if (votes_.size() >= static_cast<std::size_t>(quorum())) become_leader();
}

void RaftNode::handle_append_response(NodeId peer, const AppendEntriesResponse& response) {
    if (response.term > current_term_) {
        become_follower(response.term);
        return;
    }
    if (role_ != Role::Leader || response.term != current_term_) return;

    if (response.success) {
        const LogIndex matched = std::max(match_index_[peer], response.match_index);
        match_index_[peer] = matched;
        next_index_[peer] = matched + 1;
        update_commit_index();
        return;
    }

    if (response.conflict_index > 0) {
        next_index_[peer] = std::max<LogIndex>(1, response.conflict_index);
    } else {
        next_index_[peer] = std::max<LogIndex>(1, next_index_[peer] - 1);
    }
}

bool RaftNode::propose(const std::string& command) {
    if (role_ != Role::Leader) return false;
    log_.push_back(LogEntry{last_log_index() + 1, current_term_, command});
    return true;
}

NodeId RaftNode::id() const { return id_; }

Role RaftNode::role() const { return role_; }

Term RaftNode::term() const { return current_term_; }

LogIndex RaftNode::commit_index() const { return commit_index_; }

LogIndex RaftNode::last_log_index() const { return static_cast<LogIndex>(log_.size()) - 1; }

Term RaftNode::last_log_term() const { return log_.back().term; }

const std::vector<LogEntry>& RaftNode::log() const { return log_; }

std::optional<NodeId> RaftNode::leader_id() const { return leader_id_; }

int RaftNode::election_elapsed() const { return election_elapsed_; }

int RaftNode::election_timeout() const { return election_timeout_; }

LogIndex RaftNode::match_index(NodeId peer) const {
    auto it = match_index_.find(peer);
    return it == match_index_.end() ? 0 : it->second;
}

int RaftNode::quorum() const { return total_nodes_ / 2 + 1; }

void RaftNode::become_follower(Term term) {
    if (term > current_term_) {
        current_term_ = term;
        voted_for_.reset();
    }
    role_ = Role::Follower;
    leader_id_.reset();
    votes_.clear();
    election_elapsed_ = 0;
}

void RaftNode::become_leader() {
    role_ = Role::Leader;
    leader_id_ = id_;
    election_elapsed_ = 0;
    for (NodeId peer = 0; peer < total_nodes_; ++peer) {
        if (peer == id_) continue;
        next_index_[peer] = last_log_index() + 1;
        match_index_[peer] = 0;
    }
}

Term RaftNode::term_at(LogIndex index) const {
    if (index <= 0) return 0;
    if (index >= static_cast<LogIndex>(log_.size())) return -1;
    return log_[static_cast<std::size_t>(index)].term;
}

bool RaftNode::is_log_up_to_date(Term last_term, LogIndex last_index) const {
    if (last_term != last_log_term()) return last_term > last_log_term();
    return last_index >= last_log_index();
}

void RaftNode::update_commit_index() {
    for (LogIndex n = last_log_index(); n > commit_index_; --n) {
        if (term_at(n) != current_term_) continue;
        int count = 1;  // leader itself
        for (NodeId peer = 0; peer < total_nodes_; ++peer) {
            if (peer == id_) continue;
            if (match_index(peer) >= n) ++count;
        }
        if (count >= quorum()) {
            commit_index_ = n;
            break;
        }
    }
}

void RaftNode::reset_election_timer() { election_elapsed_ = 0; }

}  // namespace archdesign
