#pragma once

#include "epoll_poller.hpp"

#include <cstddef>
#include <memory>
#include <vector>

namespace reactor_lab {

class Channel;

class EventLoop {
public:
    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    int runOnce(int timeout_ms);
    void updateChannel(Channel* channel);
    void removeChannel(Channel* channel);

    int iteration() const { return iteration_; }
    bool event_handling() const { return event_handling_; }
    std::size_t channelCount() const { return poller_->channelCount(); }
    const PollerStats& stats() const { return poller_->stats(); }

private:
    std::unique_ptr<EpollPoller> poller_;
    std::vector<Channel*> active_channels_;
    int iteration_ = 0;
    bool event_handling_ = false;
};

} // namespace reactor_lab
