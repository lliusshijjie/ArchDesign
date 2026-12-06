#include "group_coordinator.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

GroupCoordinator::GroupCoordinator(std::string group, OffsetStore& offsets,
                                   i64 session_timeout_ms)
    : group_(std::move(group)), offsets_(offsets), session_timeout_ms_(session_timeout_ms) {}

JoinResult GroupCoordinator::join(const std::string& member_id,
                                  const std::vector<std::string>& topics, i64 now_ms) {
    if (member_id.empty()) throw std::invalid_argument("member id must not be empty");

    const bool was_empty = members_.empty();
    auto [it, inserted] = members_.try_emplace(member_id, Member{topics, now_ms});
    if (!inserted) {
        it->second.topics = topics;
        it->second.last_heartbeat_ms = now_ms;
    }
    if (was_empty) leader_ = member_id;

    ++generation_;
    clear_assignments();
    state_ = GroupState::PreparingRebalance;

    return JoinResult{generation_, member_id, leader_, members()};
}

SyncResult GroupCoordinator::sync(const std::string& member_id, Generation generation,
                                  const std::optional<Assignment>& leader_assignment,
                                  i64 now_ms) {
    auto member = members_.find(member_id);
    if (member == members_.end()) throw UnknownMember();
    if (generation != generation_) throw IllegalGeneration();
    member->second.last_heartbeat_ms = now_ms;

    if (leader_assignment) {
        if (member_id != leader_) throw NotLeader();
        for (const auto& name : members()) {
            if (leader_assignment->count(name) == 0) {
                throw std::invalid_argument("assignment misses group member");
            }
        }
        assignments_ = *leader_assignment;
        state_ = GroupState::Stable;
        return SyncResult{generation_, assignments_[member_id]};
    }

    if (assignments_.empty()) throw RebalanceInProgress();
    state_ = GroupState::Stable;
    return SyncResult{generation_, assignments_[member_id]};
}

bool GroupCoordinator::leave(const std::string& member_id, i64 now_ms) {
    (void)now_ms;
    auto it = members_.find(member_id);
    if (it == members_.end()) return false;

    members_.erase(it);
    ++generation_;
    clear_assignments();
    if (members_.empty()) {
        state_ = GroupState::Empty;
        leader_.clear();
    } else {
        state_ = GroupState::PreparingRebalance;
        choose_leader();
    }
    return true;
}

bool GroupCoordinator::heartbeat(const std::string& member_id, i64 now_ms) {
    auto it = members_.find(member_id);
    if (it == members_.end()) return false;
    it->second.last_heartbeat_ms = now_ms;
    return true;
}

std::size_t GroupCoordinator::expire(i64 now_ms) {
    std::size_t removed = 0;
    for (auto it = members_.begin(); it != members_.end();) {
        if (now_ms - it->second.last_heartbeat_ms > session_timeout_ms_) {
            it = members_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    if (removed > 0) {
        ++generation_;
        clear_assignments();
        if (members_.empty()) {
            state_ = GroupState::Empty;
            leader_.clear();
        } else {
            state_ = GroupState::PreparingRebalance;
            choose_leader();
        }
    }
    return removed;
}

void GroupCoordinator::commit(const std::string& member_id, Generation generation,
                              const std::map<Partition, Offset>& offsets, i64 now_ms) {
    (void)now_ms;
    if (members_.find(member_id) == members_.end()) throw UnknownMember();
    if (generation != generation_) throw IllegalGeneration();
    offsets_.commit(group_, member_id, generation, offsets);
}

std::optional<Offset> GroupCoordinator::fetch(Partition partition) const {
    return offsets_.fetch(group_, partition);
}

std::optional<Offset> GroupCoordinator::fetch_or_reset(Partition partition,
                                                       ResetPolicy policy) const {
    return offsets_.fetch_or_reset(group_, partition, policy);
}

Generation GroupCoordinator::generation() const { return generation_; }

GroupState GroupCoordinator::state() const { return state_; }

std::string GroupCoordinator::leader() const { return leader_; }

std::vector<std::string> GroupCoordinator::members() const {
    std::vector<std::string> out;
    out.reserve(members_.size());
    for (const auto& [name, member] : members_) {
        (void)member;
        out.push_back(name);
    }
    return out;
}

PartitionList GroupCoordinator::assignment(const std::string& member_id) const {
    auto it = assignments_.find(member_id);
    return it == assignments_.end() ? PartitionList{} : it->second;
}

const std::map<std::string, PartitionList>& GroupCoordinator::assignments() const {
    return assignments_;
}

void GroupCoordinator::clear_assignments() { assignments_.clear(); }

void GroupCoordinator::choose_leader() {
    if (members_.empty()) {
        leader_.clear();
        return;
    }
    if (members_.count(leader_) == 0) leader_ = members_.begin()->first;
}

}  // namespace archdesign
