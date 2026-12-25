#include "task_store.hpp"

#include <algorithm>

namespace archdesign {

bool FencedResultSink::write(const std::string& task_key, const std::string& result,
                             FencingToken token) {
    auto it = entries_.find(task_key);
    if (it != entries_.end() && token <= it->second.token) {
        ++rejected_count_;
        return false;
    }
    entries_[task_key] = Entry{result, token};
    return true;
}

std::optional<std::string> FencedResultSink::read(const std::string& task_key) const {
    auto it = entries_.find(task_key);
    if (it == entries_.end()) return std::nullopt;
    return it->second.result;
}

FencingToken FencedResultSink::last_token(const std::string& task_key) const {
    auto it = entries_.find(task_key);
    return it == entries_.end() ? 0 : it->second.token;
}

std::uint64_t FencedResultSink::rejected_count() const { return rejected_count_; }

std::string TaskStore::effective_key(const TaskRecord& rec) const {
    return rec.spec.idempotency_key.empty() ? ("task-" + std::to_string(rec.id))
                                            : rec.spec.idempotency_key;
}

std::pair<TaskId, bool> TaskStore::submit(const TaskSpec& spec, Ms now_ms) {
    if (!spec.idempotency_key.empty()) {
        auto it = idempotency_index_.find(spec.idempotency_key);
        if (it != idempotency_index_.end()) {
            ++metrics_.deduped;
            return {it->second, false};
        }
    }

    const TaskId id = next_task_id_++;
    TaskRecord rec;
    rec.id = id;
    rec.spec = spec;
    rec.spec.max_attempts = std::max(1, rec.spec.max_attempts);
    rec.spec.lease_ttl_ms = std::max<Ms>(1, rec.spec.lease_ttl_ms);
    rec.state = TaskState::Pending;
    rec.next_run_at_ms = std::max(now_ms, spec.run_at_ms);

    if (!spec.idempotency_key.empty()) {
        idempotency_index_[spec.idempotency_key] = id;
    }
    tasks_.emplace(id, std::move(rec));
    ++metrics_.submitted;
    return {id, true};
}

std::optional<LeaseGrant> TaskStore::claim_ready_for(const WorkerInfo& worker, Ms now_ms) {
    if (!worker.alive || worker.in_flight >= worker.capacity) return std::nullopt;

    TaskRecord* best = nullptr;
    for (auto& [id, rec] : tasks_) {
        if (rec.state != TaskState::Pending) continue;
        if (rec.next_run_at_ms > now_ms) continue;
        if (!rec.spec.required_label.empty() &&
            worker.labels.count(rec.spec.required_label) == 0) {
            continue;
        }
        if (best == nullptr || rec.spec.priority > best->spec.priority ||
            (rec.spec.priority == best->spec.priority && rec.next_run_at_ms < best->next_run_at_ms) ||
            (rec.spec.priority == best->spec.priority &&
             rec.next_run_at_ms == best->next_run_at_ms && rec.id < best->id)) {
            best = &rec;
        }
    }
    if (best == nullptr) return std::nullopt;

    best->state = TaskState::Leased;
    ++best->attempt;
    best->lease_owner = worker.id;
    best->fencing_token = next_token_++;
    best->lease_until_ms = now_ms + best->spec.lease_ttl_ms;
    ++metrics_.dispatched;

    return LeaseGrant{best->id, worker.id, best->fencing_token, best->attempt,
                      best->lease_until_ms};
}

bool TaskStore::renew_lease(TaskId task_id, const WorkerId& worker_id, FencingToken token,
                            Ms now_ms) {
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    TaskRecord& rec = it->second;
    if (rec.state != TaskState::Leased || rec.lease_owner != worker_id ||
        rec.fencing_token != token || now_ms >= rec.lease_until_ms) {
        ++metrics_.fencing_rejected;
        return false;
    }
    rec.lease_until_ms = now_ms + rec.spec.lease_ttl_ms;
    return true;
}

bool TaskStore::complete(TaskId task_id, const WorkerId& worker_id, FencingToken token,
                         const std::string& result, Ms now_ms) {
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    TaskRecord& rec = it->second;
    if (rec.state != TaskState::Leased || rec.lease_owner != worker_id ||
        rec.fencing_token != token) {
        ++metrics_.fencing_rejected;
        return false;
    }
    if (!sink_.write(effective_key(rec), result, token)) {
        ++metrics_.fencing_rejected;
        return false;
    }

    rec.state = TaskState::Succeeded;
    rec.result = result;
    rec.lease_owner.clear();
    rec.lease_until_ms = 0;
    ++metrics_.succeeded;

    // 周期任务幂等重排下一个触发周期。
    if (rec.spec.interval_ms > 0) {
        TaskSpec next = rec.spec;
        const std::string base =
            rec.spec.idempotency_key.empty() ? ("periodic-" + std::to_string(rec.id))
                                             : rec.spec.idempotency_key;
        const std::uint64_t next_seq = rec.period_seq + 1;
        next.idempotency_key = base + ":p" + std::to_string(next_seq);
        next.run_at_ms = now_ms + rec.spec.interval_ms;
        auto [nid, created] = submit(next, now_ms);
        if (created) tasks_.at(nid).period_seq = next_seq;
    }
    return true;
}

bool TaskStore::fail(TaskId task_id, const WorkerId& worker_id, FencingToken token, bool retryable,
                     Ms now_ms) {
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    TaskRecord& rec = it->second;
    if (rec.state != TaskState::Leased || rec.lease_owner != worker_id ||
        rec.fencing_token != token) {
        ++metrics_.fencing_rejected;
        return false;
    }

    rec.lease_owner.clear();
    rec.lease_until_ms = 0;
    if (retryable && rec.attempt < rec.spec.max_attempts) {
        const int exp = std::min(std::max(0, rec.attempt - 1), 10);
        rec.next_run_at_ms = now_ms + rec.spec.base_backoff_ms * (1LL << exp);
        rec.state = TaskState::Pending;
        ++metrics_.retries;
    } else {
        rec.state = TaskState::DeadLetter;
        ++metrics_.dead_lettered;
    }
    return true;
}

std::vector<TaskId> TaskStore::reclaim_expired(Ms now_ms) {
    std::vector<TaskId> reclaimed;
    for (auto& [id, rec] : tasks_) {
        if (rec.state != TaskState::Leased || now_ms < rec.lease_until_ms) continue;
        rec.lease_owner.clear();
        rec.lease_until_ms = 0;
        if (rec.attempt < rec.spec.max_attempts) {
            rec.state = TaskState::Pending;
            rec.next_run_at_ms = now_ms;
        } else {
            rec.state = TaskState::DeadLetter;
            ++metrics_.dead_lettered;
        }
        ++metrics_.reclaimed;
        reclaimed.push_back(id);
    }
    return reclaimed;
}

bool TaskStore::cancel(TaskId task_id) {
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    TaskRecord& rec = it->second;
    if (rec.state == TaskState::Succeeded || rec.state == TaskState::DeadLetter ||
        rec.state == TaskState::Cancelled) {
        return false;
    }
    rec.state = TaskState::Cancelled;
    rec.lease_owner.clear();
    rec.lease_until_ms = 0;
    return true;
}

const TaskRecord& TaskStore::get(TaskId task_id) const { return tasks_.at(task_id); }
const std::map<TaskId, TaskRecord>& TaskStore::all_tasks() const { return tasks_; }
const FencedResultSink& TaskStore::sink() const { return sink_; }
const SchedulerMetrics& TaskStore::metrics() const { return metrics_; }

TaskStoreSnapshot TaskStore::export_snapshot() const {
    return TaskStoreSnapshot{next_task_id_, next_token_, tasks_, idempotency_index_, sink_, metrics_};
}

void TaskStore::restore_snapshot(const TaskStoreSnapshot& snap) {
    next_task_id_ = snap.next_task_id;
    next_token_ = snap.next_token;
    tasks_ = snap.tasks;
    idempotency_index_ = snap.idempotency_index;
    sink_ = snap.sink;
    metrics_ = snap.metrics;
}

}  // namespace archdesign
