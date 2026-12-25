// executor.cpp
//
// Day 55 有界线程池实现。

#include "executor.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

Executor::Executor(std::size_t num_threads, std::size_t max_queue, RejectPolicy policy)
    : max_queue_(std::max<std::size_t>(1, max_queue)), policy_(policy) {
    const std::size_t threads = std::max<std::size_t>(1, num_threads);
    workers_.reserve(threads);
    for (std::size_t i = 0; i < threads; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
}

Executor::~Executor() {
    shutdown();
}

bool Executor::submit(std::function<void()> task) {
    if (!task) {
        return false;
    }
    bool run_inline = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stopping_) {
            ++rejected_;
            return false;
        }
        if (queue_.size() >= max_queue_) {
            if (policy_ == RejectPolicy::CallerRuns) {
                run_inline = true;
            } else {
                ++rejected_;
                return false;
            }
        } else {
            queue_.push_back(std::move(task));
            cv_.notify_one();
            return true;
        }
    }

    if (run_inline) {
        ++caller_runs_;
        task();
        ++completed_;
        return true;
    }
    return false;
}

void Executor::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stopping_) {
            return;
        }
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& w : workers_) {
        if (w.joinable()) {
            w.join();
        }
    }
    stopped_.store(true);
}

void Executor::worker_loop() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
            if (queue_.empty() && stopping_) {
                return;
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }
        task();
        ++completed_;
    }
}

}  // namespace archdesign
