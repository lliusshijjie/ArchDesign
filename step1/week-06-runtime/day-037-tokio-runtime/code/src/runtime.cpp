#include "runtime.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

bool PollContext::consume_budget() {
    if (remaining_budget <= 0) {
        ++rt.metrics_.coop_yields;
        rt.wake(self);
        return false;
    }
    --remaining_budget;
    return true;
}

AsyncRuntime::AsyncRuntime(int coop_budget, std::size_t blocking_workers)
    : coop_budget_(std::max(1, coop_budget)), blocking_(blocking_workers) {}

TaskId AsyncRuntime::spawn(std::string name, PollFn poll_fn, CancelFn on_cancel) {
    const TaskId id = next_id_++;
    Task t;
    t.id = id;
    t.name = std::move(name);
    t.poll_fn = std::move(poll_fn);
    t.on_cancel = std::move(on_cancel);
    t.status = PollStatus::Pending;
    t.queued = true;
    tasks_.emplace(id, std::move(t));
    ready_q_.push_back(id);
    return id;
}

void AsyncRuntime::wake(TaskId id) {
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return;
    if (it->second.status != PollStatus::Pending || it->second.queued) return;
    it->second.queued = true;
    ready_q_.push_back(id);
    ++metrics_.wakes;
}

bool AsyncRuntime::cancel(TaskId id) {
    auto it = tasks_.find(id);
    if (it == tasks_.end() || it->second.status != PollStatus::Pending) return false;
    it->second.status = PollStatus::Cancelled;
    it->second.queued = false;
    ++metrics_.cancelled;
    CancelFn cb = std::move(it->second.on_cancel);
    it->second.poll_fn = {};
    if (cb) cb();
    return true;
}

void AsyncRuntime::sleep_until(TaskId id, Ms deadline_ms) { timers_.schedule(deadline_ms, id); }

void AsyncRuntime::wait_io(TaskId id, IoToken token) { io_.wait_io(token, id); }

void AsyncRuntime::notify_io(IoToken token) {
    for (TaskId id : io_.notify_ready(token)) {
        ++metrics_.io_wakes;
        wake(id);
    }
}

void AsyncRuntime::spawn_blocking(TaskId id, Ms duration_ms, std::function<void()> work) {
    blocking_.submit(id, duration_ms, now_ms_, std::move(work));
}

bool AsyncRuntime::step_once() {
    if (ready_q_.empty()) return false;
    const TaskId id = ready_q_.front();
    ready_q_.pop_front();

    auto it = tasks_.find(id);
    if (it == tasks_.end() || it->second.status != PollStatus::Pending) return true;
    it->second.queued = false;

    int budget = coop_budget_;
    PollContext ctx{*this, id, now_ms_, budget};
    ++metrics_.polls;
    PollFn fn = std::move(it->second.poll_fn);
    const PollStatus result = fn ? fn(ctx) : PollStatus::Ready;

    // 回调中可能已经取消了当前任务。
    auto post = tasks_.find(id);
    if (post == tasks_.end() || post->second.status != PollStatus::Pending) return true;
    if (result == PollStatus::Ready) {
        post->second.status = PollStatus::Ready;
        post->second.queued = false;
        post->second.poll_fn = {};
        post->second.on_cancel = {};
        ++metrics_.completed;
    } else if (result == PollStatus::Cancelled) {
        (void)cancel(id);
    } else {
        post->second.poll_fn = std::move(fn);
    }
    return true;
}

void AsyncRuntime::advance_time(Ms now_ms) {
    if (now_ms > now_ms_) now_ms_ = now_ms;
    for (TaskId id : timers_.poll_expired(now_ms_)) {
        ++metrics_.timers_fired;
        wake(id);
    }
    for (TaskId id : blocking_.advance_to(now_ms_)) {
        ++metrics_.blocking_completed;
        wake(id);
    }
}

int AsyncRuntime::run_until_idle(int max_steps) {
    int steps = 0;
    while (steps < max_steps && step_once()) {
        ++steps;
    }
    return steps;
}

void AsyncRuntime::shutdown_cancel_remaining() {
    std::vector<TaskId> pending;
    for (const auto& [id, task] : tasks_) {
        if (task.status == PollStatus::Pending) pending.push_back(id);
    }
    for (TaskId id : pending) (void)cancel(id);
    ready_q_.clear();
}

PollStatus AsyncRuntime::task_status(TaskId id) const { return tasks_.at(id).status; }
Ms AsyncRuntime::now_ms() const { return now_ms_; }
const RuntimeMetrics& AsyncRuntime::metrics() const { return metrics_; }
const BlockingPool& AsyncRuntime::blocking_pool() const { return blocking_; }
std::size_t AsyncRuntime::ready_queue_size() const { return ready_q_.size(); }

TaskSet::TaskSet(AsyncRuntime& rt) : rt_(rt) {}

TaskSet::~TaskSet() { cancel_all(); }

TaskId TaskSet::spawn(std::string name, AsyncRuntime::PollFn poll_fn,
                      AsyncRuntime::CancelFn on_cancel) {
    const TaskId id = rt_.spawn(std::move(name), std::move(poll_fn), std::move(on_cancel));
    ids_.push_back(id);
    return id;
}

void TaskSet::cancel_all() {
    for (TaskId id : ids_) (void)rt_.cancel(id);
}

std::size_t TaskSet::active_count() const {
    std::size_t count = 0;
    for (TaskId id : ids_) {
        if (rt_.task_status(id) == PollStatus::Pending) ++count;
    }
    return count;
}

std::size_t TaskSet::completed_count() const {
    std::size_t count = 0;
    for (TaskId id : ids_) {
        if (rt_.task_status(id) == PollStatus::Ready) ++count;
    }
    return count;
}

std::size_t TaskSet::cancelled_count() const {
    std::size_t count = 0;
    for (TaskId id : ids_) {
        if (rt_.task_status(id) == PollStatus::Cancelled) ++count;
    }
    return count;
}

}  // namespace archdesign
