#pragma once

#include <functional>
#include <unordered_map>

class AsyncScheduler {
public:
    AsyncScheduler();
    ~AsyncScheduler();

    AsyncScheduler(const AsyncScheduler&) = delete;
    AsyncScheduler& operator=(const AsyncScheduler&) = delete;

    bool isValid() const { return epoll_fd_ >= 0; }
    bool scheduleAfterMs(int delay_ms, std::function<void()> cb);
    int runUntilIdle();

private:
    int epoll_fd_ = -1;
    std::unordered_map<int, std::function<void()>> timers_;
};
