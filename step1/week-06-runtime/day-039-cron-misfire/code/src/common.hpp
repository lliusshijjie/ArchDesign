// common.hpp
//
// Cron / Misfire / 分布式调度器的最小类型定义。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using EpochMin = std::int64_t;
using FencingToken = std::uint64_t;

struct DateTime {
    int year = 1970;
    int month = 1;
    int day = 1;
    int hour = 0;
    int minute = 0;
    int dow = 4;  // 0=Sun..6=Sat (1970-01-01 为 Thu=4)
};

enum class MisfirePolicy {
    Ignore,       // 全部补跑
    FireOnceNow,  // 合并补跑一次
    DoNothing     // 跳过所有错过触发
};

enum class ConcurrencyPolicy {
    Allow,
    Forbid,
    Replace
};

enum class RunState {
    Running,
    Succeeded,
    Cancelled
};

struct JobSpec {
    std::string id;
    std::string cron_expr;
    MisfirePolicy misfire_policy = MisfirePolicy::FireOnceNow;
    ConcurrencyPolicy concurrency_policy = ConcurrencyPolicy::Allow;
    EpochMin misfire_threshold_min = 1;
    EpochMin starting_deadline_min = 0;  // 0 表示不限制
    EpochMin lease_ttl_min = 5;
    std::size_t max_catchup = 100;
};

struct JobRun {
    std::string job_id;
    EpochMin scheduled_min = 0;
    std::string owner;
    FencingToken fencing_token = 0;
    int attempt = 0;
    EpochMin lease_until_min = 0;
    RunState state = RunState::Running;
};

}  // namespace archdesign
