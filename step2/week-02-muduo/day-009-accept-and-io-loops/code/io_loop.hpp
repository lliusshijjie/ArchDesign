#pragma once

#include "channel.hpp"
#include "event_loop.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace muduo_mini {

long currentLinuxTid();

class IoLoop {
public:
    using Functor = std::function<void()>;

    IoLoop();
    ~IoLoop();

    IoLoop(const IoLoop&) = delete;
    IoLoop& operator=(const IoLoop&) = delete;

    void loop();
    void quit();

    void runInLoop(Functor cb);
    void queueInLoop(Functor cb);
    void wakeup();
    void drainPending();

    bool isInLoopThread() const { return currentLinuxTid() == owner_tid_; }
    long tid() const { return owner_tid_; }
    reactor_lab::EventLoop& baseLoop() { return base_loop_; }

private:
    void handleWakeupRead();
    void doPendingFunctors();

    reactor_lab::EventLoop base_loop_;
    long owner_tid_;
    int wakeup_fd_ = -1;
    reactor_lab::Channel wakeup_channel_;

    std::atomic<bool> quit_{false};
    std::atomic<bool> calling_pending_{false};

    std::mutex mutex_;
    std::vector<Functor> pending_functors_;
};

class IoLoopThread {
public:
    using ThreadInitCallback = std::function<void(IoLoop*)>;

    IoLoopThread() = default;
    ~IoLoopThread();

    IoLoopThread(const IoLoopThread&) = delete;
    IoLoopThread& operator=(const IoLoopThread&) = delete;

    IoLoop* startLoop(const ThreadInitCallback& cb);
    void stop();

private:
    std::mutex mu_;
    std::condition_variable cv_;
    bool ready_ = false;
    IoLoop* loop_ = nullptr;
    bool stopped_ = false;
    std::thread thread_;
};

class IoLoopThreadPool {
public:
    using ThreadInitCallback = std::function<void(IoLoop*)>;

    explicit IoLoopThreadPool(IoLoop* base_loop);
    ~IoLoopThreadPool();

    IoLoopThreadPool(const IoLoopThreadPool&) = delete;
    IoLoopThreadPool& operator=(const IoLoopThreadPool&) = delete;

    void setThreadNum(int num_threads) { num_threads_ = num_threads; }
    void start(const ThreadInitCallback& cb);
    IoLoop* getNextLoop();
    void stop();

private:
    IoLoop* base_loop_;
    int num_threads_ = 0;
    std::size_t next_ = 0;
    std::vector<std::unique_ptr<IoLoopThread>> threads_;
    std::vector<IoLoop*> loops_;
};

} // namespace muduo_mini
