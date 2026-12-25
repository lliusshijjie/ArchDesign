#include "raft_node.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace archdesign {

RaftNode::RaftNode(NodeId id, ClusterConfig initial_config, int election_timeout,
                   int lease_duration)
    : id_(id),
      config_(std::move(initial_config)),
      snapshot_config_(config_),
      election_timeout_(std::max(1, election_timeout)),
      lease_duration_(std::max(0, lease_duration)) {
    LogEntry sentinel;
    sentinel.index = 0;
    sentinel.term = 0;
    sentinel.type = EntryType::Noop;
    log_.push_back(std::move(sentinel));
}

bool RaftNode::tick() {
    if (role_ == Role::Leader) {
        election_elapsed_ = 0;
        return false;
    }
    if (!config_.is_voter(id_)) {
        election_elapsed_ = 0;
        return false;
    }
    ++election_elapsed_;
    if (election_elapsed_ < election_timeout_) return false;
    return start_election();
}

bool RaftNode::start_election() {
    if (!config_.is_voter(id_)) return false;
    role_ = Role::Candidate;
    ++current_term_;
    voted_for_ = id_;
    leader_id_.reset();
    lease_until_tick_ = -1;
    votes_.clear();
    votes_.insert(id_);
    election_elapsed_ = 0;
    if (config_.has_quorum(votes_)) become_leader();
    return true;
}

RequestVote RaftNode::make_request_vote() const {
    return RequestVote{current_term_, id_, last_log_index(), last_log_term()};
}

VoteResponse RaftNode::handle_request_vote(const RequestVote& request) {
    if (request.term < current_term_) return VoteResponse{current_term_, false};
    if (request.term > current_term_) become_follower(request.term);

    if (!config_.is_voter(id_)) return VoteResponse{current_term_, false};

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
    next = std::max(snapshot_index_ + 1, std::min(next, last_log_index() + 1));

    const LogIndex prev = next - 1;
    std::vector<LogEntry> entries;
    const std::size_t start_offset = static_cast<std::size_t>(next - snapshot_index_);
    for (std::size_t i = start_offset; i < log_.size(); ++i) {
        entries.push_back(log_[i]);
    }
    return AppendEntries{current_term_, id_, prev, term_at(prev), std::move(entries),
                         commit_index_};
}

AppendEntries RaftNode::make_heartbeat() const {
    const LogIndex last = last_log_index();
    return AppendEntries{current_term_, id_, last, term_at(last), {}, commit_index_};
}

AppendEntriesResponse RaftNode::handle_append_entries(const AppendEntries& request) {
    if (request.term < current_term_) return AppendEntriesResponse{current_term_, false, 0, 0};
    if (request.term > current_term_) become_follower(request.term);

    role_ = Role::Follower;
    leader_id_ = request.leader_id;
    election_elapsed_ = 0;
    lease_until_tick_ = -1;

    if (request.prev_log_index < snapshot_index_) {
        // 如果携带的 entries 有一部分在快照之后，裁剪到快照边界后继续。
        bool found_match = false;
        std::size_t start_idx = 0;
        for (std::size_t i = 0; i < request.entries.size(); ++i) {
            if (request.entries[i].index == snapshot_index_ &&
                request.entries[i].term == snapshot_term_) {
                found_match = true;
                start_idx = i + 1;
                break;
            }
        }
        if (!found_match) {
            return AppendEntriesResponse{current_term_, true, snapshot_index_, 0};
        }
        bool truncated = false;
        for (std::size_t i = start_idx; i < request.entries.size(); ++i) {
            const LogEntry& entry = request.entries[i];
            if (entry.index <= last_log_index()) {
                if (term_at(entry.index) != entry.term) {
                    log_.resize(static_cast<std::size_t>(entry.index - snapshot_index_));
                    truncated = true;
                } else {
                    continue;
                }
            }
            if (entry.index == last_log_index() + 1) {
                log_.push_back(entry);
                if (entry.type == EntryType::Config) config_ = entry.config;
            }
        }
        if (truncated) rebuild_config_from_log();
        commit_index_ = std::max(commit_index_, std::min(request.leader_commit, last_log_index()));
        apply_committed();
        return AppendEntriesResponse{current_term_, true, last_log_index(), 0};
    }

    if (request.prev_log_index > last_log_index()) {
        return AppendEntriesResponse{current_term_, false, last_log_index(), last_log_index() + 1};
    }
    if (term_at(request.prev_log_index) != request.prev_log_term) {
        return AppendEntriesResponse{current_term_, false, last_log_index(),
                                     std::max(snapshot_index_ + 1, request.prev_log_index)};
    }

    bool truncated = false;
    for (const LogEntry& entry : request.entries) {
        if (entry.index <= snapshot_index_) continue;
        if (entry.index <= last_log_index()) {
            if (term_at(entry.index) != entry.term) {
                log_.resize(static_cast<std::size_t>(entry.index - snapshot_index_));
                truncated = true;
            } else {
                continue;
            }
        }
        if (entry.index == last_log_index() + 1) {
            log_.push_back(entry);
            if (entry.type == EntryType::Config) config_ = entry.config;
        }
    }
    if (truncated) rebuild_config_from_log();

    commit_index_ = std::max(commit_index_, std::min(request.leader_commit, last_log_index()));
    apply_committed();
    return AppendEntriesResponse{current_term_, true, last_log_index(), 0};
}

InstallSnapshot RaftNode::make_install_snapshot() const {
    Snapshot snap;
    snap.last_included_index = snapshot_index_;
    snap.last_included_term = snapshot_term_;
    snap.kv = sm_.export_state();
    snap.config = snapshot_config_;
    return InstallSnapshot{current_term_, id_, std::move(snap)};
}

InstallSnapshotResponse RaftNode::handle_install_snapshot(const InstallSnapshot& request) {
    if (request.term < current_term_) {
        return InstallSnapshotResponse{current_term_, snapshot_index_, false};
    }
    if (request.term > current_term_) become_follower(request.term);

    role_ = Role::Follower;
    leader_id_ = request.leader_id;
    election_elapsed_ = 0;
    lease_until_tick_ = -1;

    const Snapshot& snap = request.snapshot;
    if (snap.last_included_index <= snapshot_index_ ||
        snap.last_included_index <= commit_index_) {
        return InstallSnapshotResponse{current_term_, snapshot_index_, false};
    }

    std::vector<LogEntry> new_log;
    LogEntry sentinel;
    sentinel.index = snap.last_included_index;
    sentinel.term = snap.last_included_term;
    sentinel.type = EntryType::Noop;
    new_log.push_back(sentinel);

    if (snap.last_included_index <= last_log_index() &&
        term_at(snap.last_included_index) == snap.last_included_term) {
        const std::size_t keep_from =
            static_cast<std::size_t>(snap.last_included_index - snapshot_index_) + 1;
        for (std::size_t i = keep_from; i < log_.size(); ++i) {
            new_log.push_back(log_[i]);
        }
    }

    snapshot_index_ = snap.last_included_index;
    snapshot_term_ = snap.last_included_term;
    snapshot_config_ = snap.config;
    log_ = std::move(new_log);
    sm_.restore(snap.kv);
    commit_index_ = std::max(commit_index_, snapshot_index_);
    last_applied_ = snapshot_index_;
    rebuild_config_from_log();
    apply_committed();
    return InstallSnapshotResponse{current_term_, snapshot_index_, true};
}

void RaftNode::handle_vote_response(NodeId peer, const VoteResponse& response) {
    if (response.term > current_term_) {
        become_follower(response.term);
        return;
    }
    if (role_ != Role::Candidate || response.term != current_term_) return;
    if (!response.granted) return;
    if (!config_.is_voter(peer)) return;
    votes_.insert(peer);
    if (config_.has_quorum(votes_)) become_leader();
}

void RaftNode::handle_append_response(NodeId peer, const AppendEntriesResponse& response) {
    if (response.term > current_term_) {
        become_follower(response.term);
        return;
    }
    if (role_ != Role::Leader || response.term != current_term_) return;

    ensure_peer_progress(peer);
    if (response.success) {
        const LogIndex matched = std::max(match_index_[peer], response.match_index);
        match_index_[peer] = matched;
        next_index_[peer] = std::max(next_index_[peer], matched + 1);
        update_commit_index();
        return;
    }

    if (response.conflict_index > 0) {
        next_index_[peer] = std::max<LogIndex>(1, response.conflict_index);
    } else {
        next_index_[peer] = std::max<LogIndex>(1, next_index_[peer] - 1);
    }
}

void RaftNode::handle_install_snapshot_response(NodeId peer,
                                                const InstallSnapshotResponse& response) {
    if (response.term > current_term_) {
        become_follower(response.term);
        return;
    }
    if (role_ != Role::Leader || response.term != current_term_) return;
    ensure_peer_progress(peer);
    if (response.last_included_index > match_index_[peer]) {
        match_index_[peer] = response.last_included_index;
        next_index_[peer] = match_index_[peer] + 1;
        update_commit_index();
    }
}

bool RaftNode::propose(const std::string& command) {
    if (role_ != Role::Leader) return false;
    LogEntry entry;
    entry.index = last_log_index() + 1;
    entry.term = current_term_;
    entry.type = EntryType::Command;
    entry.command = command;
    log_.push_back(std::move(entry));
    update_commit_index();
    return true;
}

bool RaftNode::propose_add_learner(NodeId learner_id) {
    if (role_ != Role::Leader) return false;
    if (config_.is_voter(learner_id) || config_.is_learner(learner_id)) return false;
    ClusterConfig next = config_;
    next.learners.insert(learner_id);
    append_config_entry(next);
    ensure_peer_progress(learner_id);
    update_commit_index();
    return true;
}

bool RaftNode::propose_config_change(const std::set<NodeId>& new_voters) {
    if (role_ != Role::Leader || new_voters.empty() || config_.is_joint()) return false;
    ClusterConfig joint = config_;
    joint.new_voters = new_voters;
    for (NodeId v : new_voters) {
        joint.learners.erase(v);
        if (v != id_) ensure_peer_progress(v);
    }
    append_config_entry(joint);
    pending_joint_index_ = last_log_index();
    finalizing_new_config_ = false;
    final_config_index_ = 0;
    update_commit_index();
    return true;
}

void RaftNode::apply_committed() {
    while (last_applied_ < commit_index_) {
        const LogIndex idx = last_applied_ + 1;
        const LogEntry& entry = entry_at(idx);
        if (entry.type == EntryType::Command) {
            sm_.apply(entry.command);
        }
        last_applied_ = idx;
    }
}

bool RaftNode::take_snapshot() {
    apply_committed();
    if (last_applied_ <= snapshot_index_) return false;

    const LogIndex cut_index = last_applied_;
    const Term cut_term = term_at(cut_index);
    ClusterConfig cfg_at_cut = snapshot_config_;
    const std::size_t cut_offset = static_cast<std::size_t>(cut_index - snapshot_index_);
    for (std::size_t i = 1; i <= cut_offset; ++i) {
        if (log_[i].type == EntryType::Config) cfg_at_cut = log_[i].config;
    }

    std::vector<LogEntry> compacted;
    LogEntry sentinel;
    sentinel.index = cut_index;
    sentinel.term = cut_term;
    sentinel.type = EntryType::Noop;
    compacted.push_back(std::move(sentinel));
    for (std::size_t i = cut_offset + 1; i < log_.size(); ++i) {
        compacted.push_back(std::move(log_[i]));
    }

    snapshot_index_ = cut_index;
    snapshot_term_ = cut_term;
    snapshot_config_ = std::move(cfg_at_cut);
    log_ = std::move(compacted);
    return true;
}

bool RaftNode::needs_snapshot(NodeId peer) const {
    auto it = next_index_.find(peer);
    if (it == next_index_.end()) return false;
    return it->second <= snapshot_index_;
}

bool RaftNode::can_serve_read_index() const {
    return role_ == Role::Leader && has_committed_current_term();
}

ReadResult RaftNode::read_from_state_machine(const std::string& key, LogIndex read_index) const {
    if (role_ != Role::Leader) return ReadResult{ReadStatus::NotLeader, "", read_index};
    if (!has_committed_current_term()) {
        return ReadResult{ReadStatus::NoCurrentTermCommit, "", read_index};
    }
    auto val = sm_.get(key);
    if (!val.has_value()) return ReadResult{ReadStatus::NotFound, "", read_index};
    return ReadResult{ReadStatus::Ok, *val, read_index};
}

void RaftNode::refresh_lease(Tick now_tick, const std::set<NodeId>& acked_peers) {
    if (role_ != Role::Leader) return;
    std::set<NodeId> votes = acked_peers;
    votes.insert(id_);
    if (config_.has_quorum(votes)) {
        lease_until_tick_ = std::max(lease_until_tick_, now_tick + lease_duration_);
    }
}

ReadResult RaftNode::lease_read(const std::string& key, Tick now_tick) {
    if (role_ != Role::Leader) return ReadResult{ReadStatus::NotLeader, "", commit_index_};
    if (!has_committed_current_term()) {
        return ReadResult{ReadStatus::NoCurrentTermCommit, "", commit_index_};
    }
    if (now_tick > lease_until_tick_) {
        return ReadResult{ReadStatus::LeaseExpired, "", commit_index_};
    }
    apply_committed();
    auto val = sm_.get(key);
    if (!val.has_value()) return ReadResult{ReadStatus::NotFound, "", commit_index_};
    return ReadResult{ReadStatus::Ok, *val, commit_index_};
}

NodeId RaftNode::id() const { return id_; }
Role RaftNode::role() const { return role_; }
Term RaftNode::term() const { return current_term_; }
LogIndex RaftNode::commit_index() const { return commit_index_; }
LogIndex RaftNode::last_applied() const { return last_applied_; }
LogIndex RaftNode::last_log_index() const {
    return snapshot_index_ + static_cast<LogIndex>(log_.size()) - 1;
}
Term RaftNode::last_log_term() const { return log_.back().term; }
LogIndex RaftNode::snapshot_index() const { return snapshot_index_; }
Term RaftNode::snapshot_term() const { return snapshot_term_; }
std::size_t RaftNode::log_entry_count() const { return log_.size() - 1; }
const ClusterConfig& RaftNode::config() const { return config_; }
std::optional<NodeId> RaftNode::leader_id() const { return leader_id_; }
Tick RaftNode::lease_until_tick() const { return lease_until_tick_; }

LogIndex RaftNode::match_index(NodeId peer) const {
    auto it = match_index_.find(peer);
    return it == match_index_.end() ? 0 : it->second;
}

LogIndex RaftNode::next_index(NodeId peer) const {
    auto it = next_index_.find(peer);
    return it == next_index_.end() ? last_log_index() + 1 : it->second;
}

bool RaftNode::has_committed_current_term() const {
    return commit_index_ > 0 && term_at(commit_index_) == current_term_;
}

std::optional<std::string> RaftNode::get_kv(const std::string& key) const { return sm_.get(key); }

const LogEntry& RaftNode::entry_at(LogIndex index) const {
    if (index < snapshot_index_ || index > last_log_index()) {
        throw std::out_of_range("log index out of range");
    }
    return log_[static_cast<std::size_t>(index - snapshot_index_)];
}

std::set<NodeId> RaftNode::replication_peers() const {
    std::set<NodeId> peers = config_.all_members();
    peers.erase(id_);
    return peers;
}

void RaftNode::become_follower(Term term) {
    if (term > current_term_) {
        current_term_ = term;
        voted_for_.reset();
    }
    role_ = Role::Follower;
    leader_id_.reset();
    lease_until_tick_ = -1;
    votes_.clear();
    election_elapsed_ = 0;
}

void RaftNode::become_leader() {
    role_ = Role::Leader;
    leader_id_ = id_;
    election_elapsed_ = 0;
    lease_until_tick_ = -1;
    next_index_.clear();
    match_index_.clear();
    for (NodeId peer : config_.all_members()) {
        if (peer == id_) continue;
        next_index_[peer] = last_log_index() + 1;
        match_index_[peer] = 0;
    }

    // 当选后立即追加当前 term 的 Noop 条目，提交后解锁线性一致读。
    LogEntry noop;
    noop.index = last_log_index() + 1;
    noop.term = current_term_;
    noop.type = EntryType::Noop;
    log_.push_back(std::move(noop));
    update_commit_index();
}

Term RaftNode::term_at(LogIndex index) const {
    if (index == snapshot_index_) return snapshot_term_;
    if (index < snapshot_index_ || index > last_log_index()) return -1;
    return log_[static_cast<std::size_t>(index - snapshot_index_)].term;
}

bool RaftNode::is_log_up_to_date(Term last_term, LogIndex last_index) const {
    if (last_term != last_log_term()) return last_term > last_log_term();
    return last_index >= last_log_index();
}

void RaftNode::update_commit_index() {
    for (LogIndex n = last_log_index(); n > commit_index_; --n) {
        if (term_at(n) != current_term_) continue;
        std::set<NodeId> acks;
        acks.insert(id_);
        for (NodeId peer : config_.all_voters()) {
            if (peer == id_) continue;
            if (match_index(peer) >= n) acks.insert(peer);
        }
        if (config_.has_quorum(acks)) {
            commit_index_ = n;
            break;
        }
    }
    apply_committed();
    maybe_finalize_config();
}

void RaftNode::maybe_finalize_config() {
    if (role_ != Role::Leader) return;
    if (pending_joint_index_ > 0 && !finalizing_new_config_ &&
        commit_index_ >= pending_joint_index_ && config_.is_joint()) {
        ClusterConfig final_cfg;
        final_cfg.voters = config_.new_voters;
        final_cfg.learners = config_.learners;
        append_config_entry(final_cfg);
        finalizing_new_config_ = true;
        final_config_index_ = last_log_index();
        pending_joint_index_ = 0;
        // C_new 自己也可能已达成多数派（例如单节点或 leader 不在 C_new 但已 ack）
        update_commit_index();
        return;
    }
    if (finalizing_new_config_ && final_config_index_ > 0 &&
        commit_index_ >= final_config_index_) {
        finalizing_new_config_ = false;
        final_config_index_ = 0;
        if (!config_.is_voter(id_)) {
            become_follower(current_term_);
        }
    }
}

void RaftNode::rebuild_config_from_log() {
    config_ = snapshot_config_;
    for (std::size_t i = 1; i < log_.size(); ++i) {
        if (log_[i].type == EntryType::Config) config_ = log_[i].config;
    }
}

void RaftNode::ensure_peer_progress(NodeId peer) {
    if (peer == id_) return;
    if (next_index_.find(peer) == next_index_.end()) {
        next_index_[peer] = last_log_index() + 1;
        match_index_[peer] = 0;
    }
}

void RaftNode::append_config_entry(const ClusterConfig& cfg) {
    LogEntry entry;
    entry.index = last_log_index() + 1;
    entry.term = current_term_;
    entry.type = EntryType::Config;
    entry.config = cfg;
    config_ = cfg;
    log_.push_back(std::move(entry));
}

}  // namespace archdesign
