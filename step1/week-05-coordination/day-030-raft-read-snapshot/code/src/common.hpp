// common.hpp
//
// Day 30 Raft 扩展类型：ReadIndex、LeaseRead、Snapshot、Learner、Joint Consensus。

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace archdesign {

using NodeId = int;
using Term = std::int64_t;
using LogIndex = std::int64_t;
using Tick = std::int64_t;

enum class Role {
    Follower,
    Candidate,
    Leader
};

enum class EntryType {
    Command,
    Noop,
    Config
};

struct ClusterConfig {
    std::set<NodeId> voters;
    std::set<NodeId> new_voters;  // 非空时处于 joint consensus (C_old,new)
    std::set<NodeId> learners;

    bool is_joint() const;
    bool is_voter(NodeId id) const;
    bool is_learner(NodeId id) const;
    bool has_quorum(const std::set<NodeId>& acks) const;
    std::set<NodeId> all_members() const;
    std::set<NodeId> all_voters() const;
};

struct LogEntry {
    LogIndex index = 0;
    Term term = 0;
    EntryType type = EntryType::Command;
    std::string command;
    ClusterConfig config;
};

struct Snapshot {
    LogIndex last_included_index = 0;
    Term last_included_term = 0;
    std::map<std::string, std::string> kv;
    ClusterConfig config;
};

struct RequestVote {
    Term term = 0;
    NodeId candidate_id = 0;
    LogIndex last_log_index = 0;
    Term last_log_term = 0;
};

struct VoteResponse {
    Term term = 0;
    bool granted = false;
};

struct AppendEntries {
    Term term = 0;
    NodeId leader_id = 0;
    LogIndex prev_log_index = 0;
    Term prev_log_term = 0;
    std::vector<LogEntry> entries;
    LogIndex leader_commit = 0;
};

struct AppendEntriesResponse {
    Term term = 0;
    bool success = false;
    LogIndex match_index = 0;
    LogIndex conflict_index = 0;
};

struct InstallSnapshot {
    Term term = 0;
    NodeId leader_id = 0;
    Snapshot snapshot;
};

struct InstallSnapshotResponse {
    Term term = 0;
    LogIndex last_included_index = 0;
    bool applied = false;
};

enum class ReadStatus {
    Ok,
    NotLeader,
    NoCurrentTermCommit,
    QuorumLost,
    LeaseExpired,
    NotFound
};

struct ReadResult {
    ReadStatus status = ReadStatus::NotFound;
    std::string value;
    LogIndex read_index = 0;
};

}  // namespace archdesign
