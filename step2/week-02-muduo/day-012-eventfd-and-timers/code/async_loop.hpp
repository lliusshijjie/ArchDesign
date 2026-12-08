#pragma once

#include "channel.hpp"
#include "event_loop.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace timer_lab {

struct LoopMetrics {
    std::size_t run_inline_calls = 0;
    std::size_t run_delegated_calls = 0;
    std::size_t queued_calls = 0;
    std::size_t wakeup_writes = 0;
    std::size_t wakeup_reads = 0;
    std::size_t pending_executed = 0;
};

class AsyncLoop {
public:
    using Functor = std::function<void()>;

    explicit AsyncLoop(int poll_timeout_ms = 5000);
    ~AsyncLoop();

    AsyncLoop(const AsyncLoop&) = delete;
    AsyncLoop& operator=(const AsyncLoop&) = delete;

    void loop();
    void quit();

    void runInLoop(Functor cb);
    void queueInLoop(Functor cb);
    void wakeup();

    bool isInLoopThread() const { return std::this_thread::get_id() == owner_thread_id_; }
    std::thread::id owner_thread_id() const { return owner_thread_id_; }
    reactor_lab::EventLoop& base_loop() { return base_loop_; }
    LoopMetrics metrics() const;

private:
    void handleWakeupRead();
    void doPendingFunctors();

    int poll_timeout_ms_;
    reactor_lab::EventLoop base_loop_;
    std::thread::id owner_thread_id_;
    int wakeup_fd_ = -1;
    reactor_lab::Channel wakeup_channel_;

    std::atomic<bool> quit_{false};
    std::atomic<bool> calling_pending_functors_{false};

    mutable std::mutex mutex_;
    std::vector<Functor> pending_functors_;
    LoopMetrics metrics_;
};

} // namespace timer_lab
