#include "assignment.hpp"

#include <algorithm>
#include <set>

namespace archdesign {

namespace {

MemberList sorted_members(const MemberList& members) {
    MemberList out = members;
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

PartitionList sorted_partitions(const PartitionList& partitions) {
    PartitionList out = partitions;
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

}  // namespace

Assignment assign_range(const MemberList& members, const PartitionList& partitions) {
    const MemberList ms = sorted_members(members);
    const PartitionList ps = sorted_partitions(partitions);
    Assignment out;
    for (const auto& member : ms) out[member] = {};

    if (ms.empty()) return out;
    const std::size_t base = ps.size() / ms.size();
    const std::size_t extra = ps.size() % ms.size();
    std::size_t index = 0;
    for (std::size_t i = 0; i < ms.size(); ++i) {
        const std::size_t count = base + (i < extra ? 1 : 0);
        for (std::size_t j = 0; j < count; ++j) out[ms[i]].push_back(ps[index++]);
    }
    return out;
}

Assignment assign_round_robin(const MemberList& members, const PartitionList& partitions) {
    const MemberList ms = sorted_members(members);
    const PartitionList ps = sorted_partitions(partitions);
    Assignment out;
    for (const auto& member : ms) out[member] = {};

    if (ms.empty()) return out;
    for (std::size_t i = 0; i < ps.size(); ++i) {
        out[ms[i % ms.size()]].push_back(ps[i]);
    }
    return out;
}

CooperativePlan assign_cooperative(const Assignment& previous, const MemberList& members,
                                   const PartitionList& partitions) {
    const MemberList ms = sorted_members(members);
    const PartitionList ps = sorted_partitions(partitions);
    const std::set<Partition> valid(ps.begin(), ps.end());
    const std::set<std::string> member_set(ms.begin(), ms.end());

    CooperativePlan plan;
    for (const auto& member : ms) plan.assignment[member] = {};

    // 1. 保留仍然有效的旧 assignment；被移除的成员/分区进入 revoked。
    std::set<Partition> assigned;
    for (const auto& [member, old_parts] : previous) {
        for (Partition partition : old_parts) {
            if (member_set.count(member) == 0 || valid.count(partition) == 0) {
                plan.revoked[member].push_back(partition);
                continue;
            }
            plan.assignment[member].push_back(partition);
            assigned.insert(partition);
        }
    }

    // 2. 未分配的 partition 按“当前负载最小”分给成员。
    std::vector<Partition> unassigned;
    for (Partition partition : ps) {
        if (assigned.count(partition) == 0) unassigned.push_back(partition);
    }
    for (Partition partition : unassigned) {
        auto best = plan.assignment.begin();
        for (auto it = plan.assignment.begin(); it != plan.assignment.end(); ++it) {
            if (it->second.size() < best->second.size()) best = it;
        }
        best->second.push_back(partition);
    }

    // 3. 排序，便于稳定比较。
    for (auto& [member, parts] : plan.assignment) {
        (void)member;
        std::sort(parts.begin(), parts.end());
    }
    for (auto& [member, parts] : plan.revoked) {
        (void)member;
        std::sort(parts.begin(), parts.end());
    }
    return plan;
}

bool validate_assignment(const Assignment& assignment, const MemberList& members,
                         const PartitionList& partitions) {
    const std::set<std::string> member_set(members.begin(), members.end());
    std::set<Partition> seen;
    for (const auto& [member, parts] : assignment) {
        if (member_set.count(member) == 0) return false;
        for (Partition partition : parts) {
            if (std::find(partitions.begin(), partitions.end(), partition) == partitions.end()) {
                return false;
            }
            if (!seen.insert(partition).second) return false;
        }
    }
    return seen.size() == std::set<Partition>(partitions.begin(), partitions.end()).size();
}

}  // namespace archdesign
