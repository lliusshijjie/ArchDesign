#include "callback_executor.hpp"

CallbackExecutor::CallbackExecutor(size_t num_threads)
{
    const size_t n = (num_threads == 0) ? 1 : num_threads;
    workers_.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        workers_.emplace_back(&CallbackExecutor::workerLoop, this);
    }
}

CallbackExecutor::~CallbackExecutor()
{
    shutdown();
}

void CallbackExecutor::post(std::function<void()> fn)
{
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopping_) {
            return;
        }
        immediate_.push(std::move(fn));
    }
    cv_.notify_one();
}

void CallbackExecutor::postAfter(std::chrono::milliseconds delay, std::function<void()> fn)
{
    if (delay.count() <= 0) {
        post(std::move(fn));
        return;
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopping_) {
            return;
        }
        delayed_.push(DelayedTask{std::chrono::steady_clock::now() + delay, next_seq_++, std::move(fn)});
    }
    cv_.notify_all();
}

void CallbackExecutor::shutdown()
{
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopped_) {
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
    workers_.clear();
    std::lock_guard<std::mutex> lk(mu_);
    stopped_ = true;
}

void CallbackExecutor::workerLoop()
{
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lk(mu_);
            while (true) {
                const auto now = std::chrono::steady_clock::now();
                while (!delayed_.empty() && delayed_.top().ready_at <= now) {
                    immediate_.push(std::move(const_cast<DelayedTask&>(delayed_.top()).fn));
                    delayed_.pop();
                }

                if (!immediate_.empty()) {
                    task = std::move(immediate_.front());
                    immediate_.pop();
                    break;
                }
                if (stopping_) {
                    return;
                }
                if (!delayed_.empty()) {
                    // 按值拷贝 deadline，避免 wait_until 释放锁期间 priority_queue 扩容导致悬空引用。
                    const auto wakeup = delayed_.top().ready_at;
                    cv_.wait_until(lk, wakeup);
                } else {
                    cv_.wait(lk);
                }
            }
        }
        task();
    }
}
