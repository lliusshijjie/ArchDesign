#include "event_loop.hpp"

#include "channel.hpp"

namespace reactor_lab {

EventLoop::EventLoop() : poller_(std::make_unique<EpollPoller>()) {}

EventLoop::~EventLoop() = default;

int EventLoop::runOnce(int timeout_ms) {
    active_channels_.clear();
    const int ready = poller_->poll(timeout_ms, &active_channels_);
    ++iteration_;
    event_handling_ = true;
    for (Channel* channel : active_channels_) {
        channel->handleEvent();
    }
    event_handling_ = false;
    return ready;
}

void EventLoop::updateChannel(Channel* channel) {
    poller_->updateChannel(channel);
}

void EventLoop::removeChannel(Channel* channel) {
    poller_->removeChannel(channel);
}

} // namespace reactor_lab
