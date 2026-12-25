// runtime.hpp
//
// 单线程协作式 AsyncRuntime（含 Waker 去重、coop budget 抢占让出、
// BlockingPool/Timer/IO 集成）以及结构化并发容器 TaskSet。

#pragma once

#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "common.hpp"
#include "reactor.hpp"

namespace archdesign {

class AsyncRuntime;

struct PollContext {
    AsyncRuntime& rt;
    TaskId self = 0;
    Ms now_ms = 0;
    int& remaining_budget;

    // 消耗协作式预算；耗尽时自动 re-wake 自己并返回 false 让任务主动 yield。
    bool consume_budget();
};

class AsyncRuntime {
public:
    using PollFn = std::function<PollStatus(PollContext&)>;
    using CancelFn = std::function<void()>;

    explicit AsyncRuntime(int coop_budget = 8, std::size_t blocking_workers = 2);

    TaskId spawn(std::string name, PollFn poll_fn, CancelFn on_cancel = {});
    void wake(TaskId id);
    bool cancel(TaskId id);

    void sleep_until(TaskId id, Ms deadline_ms);
    void wait_io(TaskId id, IoToken token);
    void notify_io(IoToken token);
    void spawn_blocking(TaskId id, Ms duration_ms, std::function<void()> work);

    bool step_once();
    void advance_time(Ms now_ms);
    int run_until_idle(int max_steps = 10000);
    void shutdown_cancel_remaining();

    PollStatus task_status(TaskId id) const;
    Ms now_ms() const;
    const RuntimeMetrics& metrics() const;
    const BlockingPool& blocking_pool() const;
    std::size_t ready_queue_size() const;

private:
    friend struct PollContext;

    struct Task {
        TaskId id = 0;
        std::string name;
        PollFn poll_fn;
        CancelFn on_cancel;
        PollStatus status = PollStatus::Pending;
        bool queued = false;
    };

    int coop_budget_;
    Ms now_ms_ = 0;
    TaskId next_id_ = 1;
    std::map<TaskId, Task> tasks_;
    std::deque<TaskId> ready_q_;
    TimerDriver timers_;
    IoReactor io_;
    BlockingPool blocking_;
    RuntimeMetrics metrics_;
};

// 结构化并发容器：析构时自动取消所有未完成子任务。
class TaskSet {
public:
    explicit TaskSet(AsyncRuntime& rt);
    ~TaskSet();

    TaskSet(const TaskSet&) = delete;
    TaskSet& operator=(const TaskSet&) = delete;

    TaskId spawn(std::string name, AsyncRuntime::PollFn poll_fn,
                 AsyncRuntime::CancelFn on_cancel = {});
    void cancel_all();

    std::size_t active_count() const;
    std::size_t completed_count() const;
    std::size_t cancelled_count() const;

private:
    AsyncRuntime& rt_;
    std::vector<TaskId> ids_;
};

}  // namespace archdesign
