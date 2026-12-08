#include "io_loop.hpp"

#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>

namespace muduo_mini {

long currentLinuxTid() {
    thread_local long cached = static_cast<long>(::syscall(SYS_gettid));
    return cached;
}

IoLoop::IoLoop()
    : owner_tid_(currentLinuxTid()),
      wakeup_fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)),
      wakeup_channel_(&base_loop_, wakeup_fd_, "wakeup") {
    if (wakeup_fd_ < 0) {
        throw std::runtime_error(std::string("eventfd failed: ") + std::strerror(errno));
    }
    wakeup_channel_.setReadCallback([this]() { handleWakeupRead(); });
    wakeup_channel_.enableReading();
}

IoLoop::~IoLoop() {
    if (wakeup_channel_.index() != reactor_lab::Channel::kNew) {
        if (!wakeup_channel_.isNoneEvent()) {
            wakeup_channel_.disableAll();
        }
        wakeup_channel_.remove();
    }
    if (wakeup_fd_ >= 0) {
        ::close(wakeup_fd_);
        wakeup_fd_ = -1;
    }
}

void IoLoop::loop() {
    while (!quit_.load()) {
        base_loop_.runOnce(1000);
        doPendingFunctors();
    }
}

void IoLoop::quit() {
    quit_.store(true);
    if (!isInLoopThread()) {
        wakeup();
    }
}

void IoLoop::runInLoop(Functor cb) {
    if (isInLoopThread()) {
        cb();
    } else {
        queueInLoop(std::move(cb));
    }
}

void IoLoop::queueInLoop(Functor cb) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_functors_.push_back(std::move(cb));
    }
    if (!isInLoopThread() || calling_pending_.load()) {
        wakeup();
    }
}

void IoLoop::wakeup() {
    std::uint64_t one = 1;
    const ssize_t n = ::write(wakeup_fd_, &one, sizeof(one));
    (void)n;
}

void IoLoop::drainPending() {
    doPendingFunctors();
}

void IoLoop::handleWakeupRead() {
    std::uint64_t one = 0;
    const ssize_t n = ::read(wakeup_fd_, &one, sizeof(one));
    (void)n;
}

void IoLoop::doPendingFunctors() {
    std::vector<Functor> functors;
    calling_pending_.store(true);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        functors.swap(pending_functors_);
    }
    for (const auto& functor : functors) {
        functor();
    }
    calling_pending_.store(false);
}

IoLoopThread::~IoLoopThread() {
    stop();
}

IoLoop* IoLoopThread::startLoop(const ThreadInitCallback& cb) {
    thread_ = std::thread([this, cb]() {
        IoLoop loop;
        if (cb) {
            cb(&loop);
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            loop_ = &loop;
            ready_ = true;
        }
        cv_.notify_one();
        loop.loop();
        {
            std::lock_guard<std::mutex> lock(mu_);
            loop_ = nullptr;
        }
    });

    std::unique_lock<std::mutex> lock(mu_);
    cv_.wait(lock, [this]() { return ready_; });
    return loop_;
}

void IoLoopThread::stop() {
    if (stopped_) {
        return;
    }
    stopped_ = true;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (loop_ != nullptr) {
            loop_->quit();
        }
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

IoLoopThreadPool::IoLoopThreadPool(IoLoop* base_loop) : base_loop_(base_loop) {}

IoLoopThreadPool::~IoLoopThreadPool() {
    stop();
}

void IoLoopThreadPool::start(const ThreadInitCallback& cb) {
    if (num_threads_ <= 0) {
        if (cb) {
            cb(base_loop_);
        }
        return;
    }

    threads_.reserve(static_cast<std::size_t>(num_threads_));
    loops_.reserve(static_cast<std::size_t>(num_threads_));
    for (int i = 0; i < num_threads_; ++i) {
        auto thread = std::make_unique<IoLoopThread>();
        loops_.push_back(thread->startLoop(cb));
        threads_.push_back(std::move(thread));
    }
}

IoLoop* IoLoopThreadPool::getNextLoop() {
    if (loops_.empty()) {
        return base_loop_;
    }
    IoLoop* loop = loops_[next_];
    next_ = (next_ + 1) % loops_.size();
    return loop;
}

void IoLoopThreadPool::stop() {
    for (auto& thread : threads_) {
        thread->stop();
    }
    threads_.clear();
    loops_.clear();
}

} // namespace muduo_mini
