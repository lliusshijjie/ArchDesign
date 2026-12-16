// common.hpp
//
// Raft 的最小类型：term、日志项、RequestVote、AppendEntries。
// 日志 index 从 1 开始，index 0 是 dummy entry（term 0）。

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace archdesign {

using NodeId = int;
using Term = std::int64_t;
using LogIndex = std::int64_t;

enum class Role {
    Follower,
    Candidate,
    Leader
};

struct LogEntry {
    LogIndex index = 0;
    Term term = 0;
    std::string command;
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

}  // namespace archdesign
