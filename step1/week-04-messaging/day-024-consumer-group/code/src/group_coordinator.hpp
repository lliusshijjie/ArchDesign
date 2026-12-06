// group_coordinator.hpp
//
// 模拟 broker 端 GroupCoordinator：成员、generation、leader、Join/Sync、
// heartbeat/session timeout、offset commit 的 generation fencing。
//
// 真实 Kafka 由 leader 客户端计算 assignment；本课为可测试性，让 leader 把
// assignment 交给 coordinator 保存并下发给 follower。

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "assignment.hpp"
#include "common.hpp"
#include "offset_store.hpp"

namespace archdesign {

class IllegalGeneration : public std::runtime_error {
public:
    IllegalGeneration() : std::runtime_error("illegal generation") {}
};

class UnknownMember : public std::runtime_error {
public:
    UnknownMember() : std::runtime_error("unknown member") {}
};

class RebalanceInProgress : public std::runtime_error {
public:
    RebalanceInProgress() : std::runtime_error("rebalance in progress") {}
};

class NotLeader : public std::runtime_error {
public:
    NotLeader() : std::runtime_error("not group leader") {}
};

enum class GroupState {
    Empty,
    PreparingRebalance,
    Stable
};

struct JoinResult {
    Generation generation = 0;
    std::string member_id;
    std::string leader;
    std::vector<std::string> members;
};

struct SyncResult {
    Generation generation = 0;
    PartitionList assignment;
};

class GroupCoordinator {
public:
    explicit GroupCoordinator(std::string group, OffsetStore& offsets,
                              i64 session_timeout_ms = 10'000);

    JoinResult join(const std::string& member_id, const std::vector<std::string>& topics,
                    i64 now_ms);
    SyncResult sync(const std::string& member_id, Generation generation,
                    const std::optional<Assignment>& leader_assignment, i64 now_ms);
    bool leave(const std::string& member_id, i64 now_ms);
    bool heartbeat(const std::string& member_id, i64 now_ms);
    std::size_t expire(i64 now_ms);

    void commit(const std::string& member_id, Generation generation,
                const std::map<Partition, Offset>& offsets, i64 now_ms);
    std::optional<Offset> fetch(Partition partition) const;
    std::optional<Offset> fetch_or_reset(Partition partition, ResetPolicy policy) const;

    Generation generation() const;
    GroupState state() const;
    std::string leader() const;
    std::vector<std::string> members() const;
    PartitionList assignment(const std::string& member_id) const;
    const std::map<std::string, PartitionList>& assignments() const;

private:
    struct Member {
        std::vector<std::string> topics;
        i64 last_heartbeat_ms = 0;
    };

    void clear_assignments();
    void choose_leader();

    std::string group_;
    OffsetStore& offsets_;
    i64 session_timeout_ms_;
    Generation generation_ = 0;
    GroupState state_ = GroupState::Empty;
    std::string leader_;
    std::map<std::string, Member> members_;
    std::map<std::string, PartitionList> assignments_;
};

}  // namespace archdesign
