// reactor.hpp
//
// TimerDriver（最小堆）、IoReactor 与有界并发 BlockingPool（隔离阻塞操作）。

#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <queue>
#include <vector>

#include "common.hpp"

namespace archdesign {

class TimerDriver {
public:
    void schedule(Ms deadline_ms, TaskId task_id);
    std::vector<TaskId> poll_expired(Ms now_ms);
    std::size_t pending_count() const;

private:
    struct Entry {
        Ms deadline_ms;
        std::uint64_t seq;
        TaskId task_id;
        bool operator>(const Entry& other) const {
            if (deadline_ms != other.deadline_ms) return deadline_ms > other.deadline_ms;
            return seq > other.seq;
        }
    };

    std::uint64_t next_seq_ = 0;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> heap_;
};

class IoReactor {
public:
    void wait_io(IoToken token, TaskId task_id);
    std::vector<TaskId> notify_ready(IoToken token);
    std::size_t waiting_count() const;

private:
    std::map<IoToken, std::vector<TaskId>> waiters_;
};

class BlockingPool {
public:
    explicit BlockingPool(std::size_t max_workers = 2);

    void submit(TaskId waiter, Ms duration_ms, Ms now_ms, std::function<void()> work);
    std::vector<TaskId> advance_to(Ms now_ms);

    std::size_t active_count() const;
    std::size_t queued_count() const;
    std::size_t max_active_observed() const;

private:
    struct Job {
        TaskId waiter;
        Ms duration_ms;
        Ms finish_ms = 0;
        std::function<void()> work;
    };

    void pump(Ms now_ms);

    std::size_t max_workers_;
    std::size_t max_active_observed_ = 0;
    std::deque<Job> queued_;
    std::vector<Job> active_;
};

}  // namespace archdesign
