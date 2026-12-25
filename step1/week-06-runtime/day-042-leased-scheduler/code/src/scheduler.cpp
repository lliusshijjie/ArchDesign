#include "scheduler.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

LeasedTaskScheduler::LeasedTaskScheduler(TaskStore& store) : store_(store) {}

void LeasedTaskScheduler::register_worker(const WorkerId& id, int capacity,
                                          std::set<std::string> labels) {
    workers_[id] = WorkerInfo{id, std::max(1, capacity), 0, std::move(labels), true};
}

void LeasedTaskScheduler::set_worker_alive(const WorkerId& id, bool alive) {
    auto it = workers_.find(id);
    if (it != workers_.end()) it->second.alive = alive;
}

std::pair<TaskId, bool> LeasedTaskScheduler::submit(const TaskSpec& spec, Ms now_ms) {
    return store_.submit(spec, now_ms);
}

std::vector<LeaseGrant> LeasedTaskScheduler::tick(Ms now_ms) {
    // 1. 先回收过期租约，并同步修正原 worker 的 in-flight 计数。
    const std::vector<TaskId> reclaimed = store_.reclaim_expired(now_ms);
    if (!reclaimed.empty()) recover_from_store();

    // 2. 向所有空闲且存活的 worker 派发高优先级就绪任务。
    std::vector<LeaseGrant> grants;
    bool progress = true;
    while (progress) {
        progress = false;
        for (auto& [id, w] : workers_) {
            if (!w.alive || w.in_flight >= w.capacity) continue;
            auto grant = store_.claim_ready_for(w, now_ms);
            if (grant.has_value()) {
                ++w.in_flight;
                grants.push_back(*grant);
                progress = true;
            }
        }
    }
    return grants;
}

bool LeasedTaskScheduler::heartbeat(const LeaseGrant& grant, Ms now_ms) {
    return store_.renew_lease(grant.task_id, grant.worker_id, grant.fencing_token, now_ms);
}

bool LeasedTaskScheduler::finish_task(const LeaseGrant& grant, const std::string& result,
                                      Ms now_ms) {
    const bool ok =
        store_.complete(grant.task_id, grant.worker_id, grant.fencing_token, result, now_ms);
    if (ok) decrement_in_flight(grant.worker_id);
    return ok;
}

bool LeasedTaskScheduler::fail_task(const LeaseGrant& grant, bool retryable, Ms now_ms) {
    const bool ok = store_.fail(grant.task_id, grant.worker_id, grant.fencing_token, retryable, now_ms);
    if (ok) decrement_in_flight(grant.worker_id);
    return ok;
}

bool LeasedTaskScheduler::cancel_task(TaskId task_id) {
    const WorkerId prev_owner = store_.get(task_id).lease_owner;
    const bool ok = store_.cancel(task_id);
    if (ok && !prev_owner.empty()) decrement_in_flight(prev_owner);
    return ok;
}

void LeasedTaskScheduler::recover_from_store() {
    for (auto& [id, w] : workers_) w.in_flight = 0;
    for (const auto& [tid, rec] : store_.all_tasks()) {
        if (rec.state == TaskState::Leased && !rec.lease_owner.empty()) {
            auto it = workers_.find(rec.lease_owner);
            if (it != workers_.end()) ++it->second.in_flight;
        }
    }
}

void LeasedTaskScheduler::decrement_in_flight(const WorkerId& id) {
    auto it = workers_.find(id);
    if (it != workers_.end() && it->second.in_flight > 0) {
        --it->second.in_flight;
    }
}

const WorkerInfo& LeasedTaskScheduler::worker(const WorkerId& id) const { return workers_.at(id); }
const SchedulerMetrics& LeasedTaskScheduler::metrics() const { return store_.metrics(); }

}  // namespace archdesign
