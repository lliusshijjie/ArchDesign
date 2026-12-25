// task_store.hpp
//
// 持久化任务状态机存储与带单调 fencing 校验的结果汇（FencedResultSink）。

#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"

namespace archdesign {

class FencedResultSink {
public:
    bool write(const std::string& task_key, const std::string& result, FencingToken token);
    std::optional<std::string> read(const std::string& task_key) const;
    FencingToken last_token(const std::string& task_key) const;
    std::uint64_t rejected_count() const;

private:
    struct Entry {
        std::string result;
        FencingToken token = 0;
    };

    std::map<std::string, Entry> entries_;
    std::uint64_t rejected_count_ = 0;
};

struct TaskStoreSnapshot {
    TaskId next_task_id = 1;
    FencingToken next_token = 1;
    std::map<TaskId, TaskRecord> tasks;
    std::map<std::string, TaskId> idempotency_index;
    FencedResultSink sink;
    SchedulerMetrics metrics;
};

class TaskStore {
public:
    std::pair<TaskId, bool> submit(const TaskSpec& spec, Ms now_ms);
    std::optional<LeaseGrant> claim_ready_for(const WorkerInfo& worker, Ms now_ms);
    bool renew_lease(TaskId task_id, const WorkerId& worker_id, FencingToken token, Ms now_ms);
    bool complete(TaskId task_id, const WorkerId& worker_id, FencingToken token,
                  const std::string& result, Ms now_ms);
    bool fail(TaskId task_id, const WorkerId& worker_id, FencingToken token, bool retryable,
              Ms now_ms);
    std::vector<TaskId> reclaim_expired(Ms now_ms);
    bool cancel(TaskId task_id);

    const TaskRecord& get(TaskId task_id) const;
    const std::map<TaskId, TaskRecord>& all_tasks() const;
    const FencedResultSink& sink() const;
    const SchedulerMetrics& metrics() const;

    TaskStoreSnapshot export_snapshot() const;
    void restore_snapshot(const TaskStoreSnapshot& snap);

private:
    std::string effective_key(const TaskRecord& rec) const;

    TaskId next_task_id_ = 1;
    FencingToken next_token_ = 1;
    std::map<TaskId, TaskRecord> tasks_;
    std::map<std::string, TaskId> idempotency_index_;
    FencedResultSink sink_;
    SchedulerMetrics metrics_;
};

}  // namespace archdesign
