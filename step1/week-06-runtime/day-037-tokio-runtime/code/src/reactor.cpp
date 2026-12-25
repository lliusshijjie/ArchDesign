#include "reactor.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

void TimerDriver::schedule(Ms deadline_ms, TaskId task_id) {
    heap_.push(Entry{deadline_ms, next_seq_++, task_id});
}

std::vector<TaskId> TimerDriver::poll_expired(Ms now_ms) {
    std::vector<TaskId> ready;
    while (!heap_.empty() && heap_.top().deadline_ms <= now_ms) {
        ready.push_back(heap_.top().task_id);
        heap_.pop();
    }
    return ready;
}

std::size_t TimerDriver::pending_count() const { return heap_.size(); }

void IoReactor::wait_io(IoToken token, TaskId task_id) { waiters_[token].push_back(task_id); }

std::vector<TaskId> IoReactor::notify_ready(IoToken token) {
    auto it = waiters_.find(token);
    if (it == waiters_.end()) return {};
    std::vector<TaskId> woken = std::move(it->second);
    waiters_.erase(it);
    return woken;
}

std::size_t IoReactor::waiting_count() const {
    std::size_t total = 0;
    for (const auto& [token, vec] : waiters_) total += vec.size();
    return total;
}

BlockingPool::BlockingPool(std::size_t max_workers)
    : max_workers_(std::max<std::size_t>(1, max_workers)) {}

void BlockingPool::submit(TaskId waiter, Ms duration_ms, Ms now_ms, std::function<void()> work) {
    Job job;
    job.waiter = waiter;
    job.duration_ms = std::max<Ms>(0, duration_ms);
    job.work = std::move(work);
    queued_.push_back(std::move(job));
    pump(now_ms);
}

std::vector<TaskId> BlockingPool::advance_to(Ms now_ms) {
    std::vector<TaskId> woken;
    std::vector<Job> still_active;
    still_active.reserve(active_.size());
    for (auto& job : active_) {
        if (job.finish_ms <= now_ms) {
            if (job.work) job.work();
            woken.push_back(job.waiter);
        } else {
            still_active.push_back(std::move(job));
        }
    }
    active_ = std::move(still_active);
    pump(now_ms);
    return woken;
}

void BlockingPool::pump(Ms now_ms) {
    while (active_.size() < max_workers_ && !queued_.empty()) {
        Job job = std::move(queued_.front());
        queued_.pop_front();
        job.finish_ms = now_ms + job.duration_ms;
        active_.push_back(std::move(job));
    }
    max_active_observed_ = std::max(max_active_observed_, active_.size());
}

std::size_t BlockingPool::active_count() const { return active_.size(); }
std::size_t BlockingPool::queued_count() const { return queued_.size(); }
std::size_t BlockingPool::max_active_observed() const { return max_active_observed_; }

}  // namespace archdesign
