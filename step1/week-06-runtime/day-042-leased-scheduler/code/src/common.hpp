// common.hpp
//
// 带租约的分布式任务调度器（Week 06 复盘）的最小类型定义。

#pragma once

#include <cstdint>
#include <set>
#include <string>

namespace archdesign {

using TaskId = std::uint64_t;
using WorkerId = std::string;
using FencingToken = std::uint64_t;
using Ms = std::int64_t;

enum class TaskState {
    Pending,
    Leased,
    Succeeded,
    DeadLetter,
    Cancelled
};

struct TaskSpec {
    std::string idempotency_key;
    std::string payload;
    std::string required_label;
    int priority = 0;
    int max_attempts = 3;
    Ms base_backoff_ms = 100;
    Ms lease_ttl_ms = 500;
    Ms run_at_ms = 0;
    Ms interval_ms = 0;  // >0 时完成后自动幂等重排下一周期
};

struct TaskRecord {
    TaskId id = 0;
    TaskSpec spec;
    TaskState state = TaskState::Pending;
    int attempt = 0;
    Ms next_run_at_ms = 0;
    WorkerId lease_owner;
    FencingToken fencing_token = 0;
    Ms lease_until_ms = 0;
    std::string result;
    std::uint64_t period_seq = 0;
};

struct WorkerInfo {
    WorkerId id;
    int capacity = 1;
    int in_flight = 0;
    std::set<std::string> labels;
    bool alive = true;
};

struct LeaseGrant {
    TaskId task_id = 0;
    WorkerId worker_id;
    FencingToken fencing_token = 0;
    int attempt = 0;
    Ms lease_until_ms = 0;
};

struct SchedulerMetrics {
    std::uint64_t submitted = 0;
    std::uint64_t deduped = 0;
    std::uint64_t dispatched = 0;
    std::uint64_t reclaimed = 0;
    std::uint64_t succeeded = 0;
    std::uint64_t dead_lettered = 0;
    std::uint64_t fencing_rejected = 0;
    std::uint64_t retries = 0;
};

}  // namespace archdesign
