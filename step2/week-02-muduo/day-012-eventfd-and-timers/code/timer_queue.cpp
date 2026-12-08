#include "timer_queue.hpp"

#include "async_loop.hpp"

#include <cassert>
#include <cerrno>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <sys/timerfd.h>
#include <unistd.h>
#include <utility>

namespace timer_lab {

TimerQueue::TimerQueue(AsyncLoop* loop)
    : loop_(loop),
      timer_fd_(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)),
      timer_channel_(&loop_->base_loop(), timer_fd_, "timerfd") {
    if (timer_fd_ < 0) {
        throw std::runtime_error(std::string("timerfd_create failed: ") + std::strerror(errno));
    }
    timer_channel_.setReadCallback([this]() { handleRead(); });
    timer_channel_.enableReading();
}

TimerQueue::~TimerQueue() {
    if (timer_channel_.index() != reactor_lab::Channel::kNew) {
        if (!timer_channel_.isNoneEvent()) {
            timer_channel_.disableAll();
        }
        timer_channel_.remove();
    }
    if (timer_fd_ >= 0) {
        ::close(timer_fd_);
        timer_fd_ = -1;
    }
}

TimerId TimerQueue::addTimer(std::function<void()> cb, TimePoint when, DurationMs interval) {
    const std::uint64_t seq = next_seq_.fetch_add(1);
    loop_->runInLoop([this, seq, cb = std::move(cb), when, interval]() mutable {
        addTimerInLoop(seq, std::move(cb), when, interval);
    });
    return {seq};
}

void TimerQueue::cancel(TimerId id) {
    loop_->runInLoop([this, seq = id.sequence]() { cancelInLoop(seq); });
}

void TimerQueue::addTimerInLoop(std::uint64_t seq,
                                std::function<void()> cb,
                                TimePoint when,
                                DurationMs interval) {
    assert(loop_->isInLoopThread());
    auto timer = std::make_unique<Timer>(Timer{seq, when, interval, std::move(cb)});
    const bool earliest_changed = insert(std::move(timer));
    if (earliest_changed) {
        resetTimerfd(when);
    }
}

void TimerQueue::cancelInLoop(std::uint64_t seq) {
    assert(loop_->isInLoopThread());
    const auto it = owned_.find(seq);
    if (it != owned_.end()) {
        const bool was_earliest = !timers_.empty() && timers_.begin()->second == seq;
        timers_.erase({it->second->expiration, seq});
        owned_.erase(it);
        if (was_earliest) {
            if (!timers_.empty()) {
                resetTimerfd(timers_.begin()->first);
            } else {
                disarmTimerfd();
            }
        }
    } else if (calling_expired_timers_) {
        canceling_timers_.insert(seq);
        ++stats_.self_cancels;
    }
}

void TimerQueue::handleRead() {
    assert(loop_->isInLoopThread());
    std::uint64_t howmany = 0;
    const ssize_t n = ::read(timer_fd_, &howmany, sizeof(howmany));
    if (n == sizeof(howmany)) {
        ++stats_.timerfd_reads;
    }

    const TimePoint now = Clock::now();
    std::vector<std::unique_ptr<Timer>> expired = getExpired(now);

    calling_expired_timers_ = true;
    canceling_timers_.clear();
    for (const auto& timer : expired) {
        ++stats_.expired_callbacks;
        timer->callback();
    }
    calling_expired_timers_ = false;

    reset(expired, now);
}

std::vector<std::unique_ptr<TimerQueue::Timer>> TimerQueue::getExpired(TimePoint now) {
    std::vector<std::unique_ptr<Timer>> expired;
    const Entry sentry{now, std::numeric_limits<std::uint64_t>::max()};
    const auto end = timers_.upper_bound(sentry);
    for (auto it = timers_.begin(); it != end; ++it) {
        const auto owned_it = owned_.find(it->second);
        assert(owned_it != owned_.end());
        expired.push_back(std::move(owned_it->second));
        owned_.erase(owned_it);
    }
    timers_.erase(timers_.begin(), end);
    return expired;
}

void TimerQueue::reset(std::vector<std::unique_ptr<Timer>>& expired, TimePoint now) {
    for (auto& timer : expired) {
        if (timer->repeat() && canceling_timers_.find(timer->sequence) == canceling_timers_.end()) {
            timer->expiration = now + timer->interval;
            insert(std::move(timer));
        }
    }
    if (!timers_.empty()) {
        resetTimerfd(timers_.begin()->first);
    }
}

bool TimerQueue::insert(std::unique_ptr<Timer> timer) {
    assert(loop_->isInLoopThread());
    const TimePoint when = timer->expiration;
    const std::uint64_t seq = timer->sequence;
    const bool earliest_changed = timers_.empty() || when < timers_.begin()->first;
    timers_.insert({when, seq});
    owned_.emplace(seq, std::move(timer));
    return earliest_changed;
}

void TimerQueue::resetTimerfd(TimePoint when) {
    auto delta_us = std::chrono::duration_cast<std::chrono::microseconds>(when - Clock::now()).count();
    if (delta_us < 100) {
        delta_us = 100; // Prevent zero-valued itimerspec from disarming timerfd.
    }
    itimerspec new_value{};
    new_value.it_value.tv_sec = static_cast<std::time_t>(delta_us / 1000000);
    new_value.it_value.tv_nsec = static_cast<long>((delta_us % 1000000) * 1000);
    if (::timerfd_settime(timer_fd_, 0, &new_value, nullptr) < 0) {
        throw std::runtime_error(std::string("timerfd_settime failed: ") + std::strerror(errno));
    }
    ++stats_.timerfd_resets;
}

void TimerQueue::disarmTimerfd() {
    itimerspec zero{};
    ::timerfd_settime(timer_fd_, 0, &zero, nullptr);
}

} // namespace timer_lab
