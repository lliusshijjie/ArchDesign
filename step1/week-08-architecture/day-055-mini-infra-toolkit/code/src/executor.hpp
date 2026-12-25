// executor.hpp
//
// Day 55 线程安全有界线程池（支持 Reject / CallerRuns 与优雅排空关闭）。

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Executor {
public:
    Executor(std::size_t num_threads, std::size_t max_queue,
             RejectPolicy policy = RejectPolicy::Reject);
    ~Executor();

    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;

    bool submit(std::function<void()> task);
    void shutdown();

    std::size_t completed_count() const { return completed_.load(); }
    std::size_t rejected_count() const { return rejected_.load(); }
    std::size_t caller_runs_count() const { return caller_runs_.load(); }
    bool is_stopped() const { return stopped_.load(); }

private:
    void worker_loop();

    std::size_t max_queue_;
    RejectPolicy policy_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
    bool stopping_ = false;
    std::atomic<bool> stopped_{false};
    std::atomic<std::size_t> completed_{0};
    std::atomic<std::size_t> rejected_{0};
    std::atomic<std::size_t> caller_runs_{0};
};

}  // namespace archdesign
