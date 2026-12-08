#include "async_loop.hpp"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/eventfd.h>
#include <unistd.h>
#include <utility>

namespace timer_lab {

AsyncLoop::AsyncLoop(int poll_timeout_ms)
    : poll_timeout_ms_(poll_timeout_ms),
      owner_thread_id_(std::this_thread::get_id()),
      wakeup_fd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)),
      wakeup_channel_(&base_loop_, wakeup_fd_, "wakeup") {
    if (wakeup_fd_ < 0) {
        throw std::runtime_error(std::string("eventfd failed: ") + std::strerror(errno));
    }
    wakeup_channel_.setReadCallback([this]() { handleWakeupRead(); });
    wakeup_channel_.enableReading();
}

AsyncLoop::~AsyncLoop() {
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

void AsyncLoop::loop() {
    while (!quit_.load()) {
        base_loop_.runOnce(poll_timeout_ms_);
        doPendingFunctors();
    }
}

void AsyncLoop::quit() {
    quit_.store(true);
    if (!isInLoopThread()) {
        wakeup();
    }
}

void AsyncLoop::runInLoop(Functor cb) {
    if (isInLoopThread()) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++metrics_.run_inline_calls;
        }
        cb();
    } else {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++metrics_.run_delegated_calls;
        }
        queueInLoop(std::move(cb));
    }
}

void AsyncLoop::queueInLoop(Functor cb) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_functors_.push_back(std::move(cb));
        ++metrics_.queued_calls;
    }
    if (!isInLoopThread() || calling_pending_functors_.load()) {
        wakeup();
    }
}

void AsyncLoop::wakeup() {
    std::uint64_t one = 1;
    const ssize_t n = ::write(wakeup_fd_, &one, sizeof(one));
    if (n == sizeof(one)) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++metrics_.wakeup_writes;
    }
}

void AsyncLoop::handleWakeupRead() {
    std::uint64_t one = 0;
    const ssize_t n = ::read(wakeup_fd_, &one, sizeof(one));
    if (n == sizeof(one)) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++metrics_.wakeup_reads;
    }
}

void AsyncLoop::doPendingFunctors() {
    std::vector<Functor> functors;
    calling_pending_functors_.store(true);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        functors.swap(pending_functors_);
    }

    for (const auto& functor : functors) {
        functor();
    }

    if (!functors.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        metrics_.pending_executed += functors.size();
    }
    calling_pending_functors_.store(false);
}

LoopMetrics AsyncLoop::metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

} // namespace timer_lab
