#include "epoll_poller.hpp"

#include "channel.hpp"

#include <cassert>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace reactor_lab {

EpollPoller::EpollPoller()
    : epollfd_(::epoll_create1(EPOLL_CLOEXEC)),
      events_(kInitEventListSize) {
    if (epollfd_ < 0) {
        throw std::runtime_error(std::string("epoll_create1 failed: ") + std::strerror(errno));
    }
}

EpollPoller::~EpollPoller() {
    if (epollfd_ >= 0) {
        ::close(epollfd_);
    }
}

int EpollPoller::poll(int timeout_ms, std::vector<Channel*>* active_channels) {
    ++stats_.poll_calls;
    int num_events = 0;
    while (true) {
        num_events = ::epoll_wait(
            epollfd_,
            events_.data(),
            static_cast<int>(events_.size()),
            timeout_ms);
        if (num_events < 0 && errno == EINTR) {
            continue;
        }
        break;
    }

    if (num_events < 0) {
        throw std::runtime_error(std::string("epoll_wait failed: ") + std::strerror(errno));
    }
    if (num_events == 0) {
        ++stats_.timeout_polls;
        return 0;
    }

    stats_.ready_events_total += num_events;
    fillActiveChannels(num_events, active_channels);
    if (static_cast<std::size_t>(num_events) == events_.size()) {
        events_.resize(events_.size() * 2);
        ++stats_.events_resizes;
    }
    return num_events;
}

void EpollPoller::fillActiveChannels(int num_events, std::vector<Channel*>* active_channels) const {
    assert(static_cast<std::size_t>(num_events) <= events_.size());
    for (int i = 0; i < num_events; ++i) {
        auto* channel = static_cast<Channel*>(events_[i].data.ptr);
        assert(channels_.find(channel->fd()) != channels_.end());
        assert(channels_.at(channel->fd()) == channel);
        channel->set_revents(events_[i].events);
        active_channels->push_back(channel);
    }
}

void EpollPoller::updateChannel(Channel* channel) {
    const int index = channel->index();
    const int fd = channel->fd();

    if (index == Channel::kNew || index == Channel::kDeleted) {
        if (index == Channel::kNew) {
            assert(channels_.find(fd) == channels_.end());
            channels_[fd] = channel;
        } else {
            assert(channels_.find(fd) != channels_.end());
            assert(channels_[fd] == channel);
        }
        channel->set_index(Channel::kAdded);
        update(EPOLL_CTL_ADD, channel);
    } else {
        assert(index == Channel::kAdded);
        assert(channels_.find(fd) != channels_.end());
        assert(channels_[fd] == channel);
        if (channel->isNoneEvent()) {
            update(EPOLL_CTL_DEL, channel);
            channel->set_index(Channel::kDeleted);
        } else {
            update(EPOLL_CTL_MOD, channel);
        }
    }
}

void EpollPoller::removeChannel(Channel* channel) {
    const int fd = channel->fd();
    assert(channels_.find(fd) != channels_.end());
    assert(channels_[fd] == channel);
    assert(channel->isNoneEvent());
    const int index = channel->index();
    assert(index == Channel::kAdded || index == Channel::kDeleted);
    channels_.erase(fd);
    if (index == Channel::kAdded) {
        update(EPOLL_CTL_DEL, channel);
    }
    channel->set_index(Channel::kNew);
}

void EpollPoller::update(int operation, Channel* channel) {
    epoll_event event{};
    event.events = channel->events();
    event.data.ptr = channel;
    const int fd = channel->fd();
    if (::epoll_ctl(epollfd_, operation, fd, &event) < 0) {
        throw std::runtime_error(std::string("epoll_ctl failed: ") + std::strerror(errno));
    }
    if (operation == EPOLL_CTL_ADD) {
        ++stats_.ctl_add;
    } else if (operation == EPOLL_CTL_MOD) {
        ++stats_.ctl_mod;
    } else if (operation == EPOLL_CTL_DEL) {
        ++stats_.ctl_del;
    }
}

} // namespace reactor_lab
