// assignment.hpp
//
// 分区分配策略：range / round-robin / cooperative。
// 真实 Kafka 由 group leader 计算 assignment，coordinator 负责收集和下发；
// 本课把策略独立出来，便于单独测试。

#pragma once

#include <map>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

using MemberList = std::vector<std::string>;
using PartitionList = std::vector<Partition>;
using Assignment = std::map<std::string, PartitionList>;

Assignment assign_range(const MemberList& members, const PartitionList& partitions);
Assignment assign_round_robin(const MemberList& members, const PartitionList& partitions);

struct CooperativePlan {
    Assignment assignment;
    Assignment revoked;  // 只记录被撤销的 partition，方便测试/日志
};

// 尽量保留旧 owner，只把新增/迁移的 partition 分给负载最小的成员。
CooperativePlan assign_cooperative(const Assignment& previous, const MemberList& members,
                                  const PartitionList& partitions);

bool validate_assignment(const Assignment& assignment, const MemberList& members,
                         const PartitionList& partitions);

}  // namespace archdesign
