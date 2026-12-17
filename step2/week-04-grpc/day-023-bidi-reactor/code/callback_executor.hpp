#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

// 模拟 gRPC C++ Callback 执行线程池：所有反应回调都在工作线程异步触发，不在 Start* 调用栈上同步重入。
class CallbackExecutor {
public:
    explicit CallbackExecutor(size_t num_threads = 2);
    ~CallbackExecutor();

    CallbackExecutor(const CallbackExecutor&) = delete;
    CallbackExecutor& operator=(const CallbackExecutor&) = delete;

    void post(std::function<void()> fn);
    void postAfter(std::chrono::milliseconds delay, std::function<void()> fn);
    void shutdown();

private:
    struct DelayedTask {
        std::chrono::steady_clock::time_point ready_at;
        uint64_t seq = 0;
        std::function<void()> fn;

        bool operator>(const DelayedTask& other) const
        {
            if (ready_at != other.ready_at) {
                return ready_at > other.ready_at;
            }
            return seq > other.seq;
        }
    };

    void workerLoop();

    std::mutex mu_;
    std::condition_variable cv_;
    std::queue<std::function<void()>> immediate_;
    std::priority_queue<DelayedTask, std::vector<DelayedTask>, std::greater<DelayedTask>> delayed_;
    uint64_t next_seq_ = 1;
    bool stopping_ = false;
    bool stopped_ = false;
    std::vector<std::thread> workers_;
};
