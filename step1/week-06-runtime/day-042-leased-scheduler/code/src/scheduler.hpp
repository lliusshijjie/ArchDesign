// scheduler.hpp
//
// 协调者（Coordinator）：管理 Worker 容量与健康状态，驱动租约回收、派发与崩溃恢复。

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "common.hpp"
#include "task_store.hpp"

namespace archdesign {

class LeasedTaskScheduler {
public:
    explicit LeasedTaskScheduler(TaskStore& store);

    void register_worker(const WorkerId& id, int capacity, std::set<std::string> labels = {});
    void set_worker_alive(const WorkerId& id, bool alive);

    std::pair<TaskId, bool> submit(const TaskSpec& spec, Ms now_ms);
    std::vector<LeaseGrant> tick(Ms now_ms);

    bool heartbeat(const LeaseGrant& grant, Ms now_ms);
    bool finish_task(const LeaseGrant& grant, const std::string& result, Ms now_ms);
    bool fail_task(const LeaseGrant& grant, bool retryable, Ms now_ms);
    bool cancel_task(TaskId task_id);

    // 协调者崩溃重启后从持久化 TaskStore 重建 worker in-flight 计数。
    void recover_from_store();

    const WorkerInfo& worker(const WorkerId& id) const;
    const SchedulerMetrics& metrics() const;

private:
    void decrement_in_flight(const WorkerId& id);

    TaskStore& store_;
    std::map<WorkerId, WorkerInfo> workers_;
};

}  // namespace archdesign
