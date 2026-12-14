#include "async_scheduler.hpp"

#include <cerrno>
#include <cstdint>
#include <ctime>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <vector>

AsyncScheduler::AsyncScheduler()
{
    epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
}

AsyncScheduler::~AsyncScheduler()
{
    for (const auto& entry : timers_) {
        ::close(entry.first);
    }
    timers_.clear();
    if (epoll_fd_ >= 0) {
        ::close(epoll_fd_);
        epoll_fd_ = -1;
    }
}

bool AsyncScheduler::scheduleAfterMs(int delay_ms, std::function<void()> cb)
{
    if (epoll_fd_ < 0 || !cb) {
        return false;
    }
    const int tfd = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (tfd < 0) {
        return false;
    }

    itimerspec its{};
    const int clamped = delay_ms < 1 ? 1 : delay_ms;
    its.it_value.tv_sec = clamped / 1000;
    its.it_value.tv_nsec = static_cast<long>(clamped % 1000) * 1000000L;
    if (::timerfd_settime(tfd, 0, &its, nullptr) != 0) {
        ::close(tfd);
        return false;
    }

    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = tfd;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, tfd, &ev) != 0) {
        ::close(tfd);
        return false;
    }

    timers_.emplace(tfd, std::move(cb));
    return true;
}

int AsyncScheduler::runUntilIdle()
{
    if (epoll_fd_ < 0) {
        return -1;
    }

    int fired = 0;
    std::vector<epoll_event> events(32);
    while (!timers_.empty()) {
        const int n = ::epoll_wait(epoll_fd_, events.data(), static_cast<int>(events.size()), 5000);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }

        for (int i = 0; i < n; ++i) {
            const int tfd = events[i].data.fd;
            auto it = timers_.find(tfd);
            if (it == timers_.end()) {
                continue;
            }
            std::uint64_t expirations = 0;
            const ssize_t r = ::read(tfd, &expirations, sizeof(expirations));
            (void)r;
            auto cb = std::move(it->second);
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, tfd, nullptr);
            ::close(tfd);
            timers_.erase(it);

            ++fired;
            cb();
        }
    }
    return fired;
}
