#pragma once

#include <cstddef>
#include <sys/epoll.h>
#include <unordered_map>
#include <vector>

namespace reactor_lab {

class Channel;

struct PollerStats {
    int poll_calls = 0;
    int timeout_polls = 0;
    int ready_events_total = 0;
    int ctl_add = 0;
    int ctl_mod = 0;
    int ctl_del = 0;
    int events_resizes = 0;
};

class EpollPoller {
public:
    EpollPoller();
    ~EpollPoller();

    EpollPoller(const EpollPoller&) = delete;
    EpollPoller& operator=(const EpollPoller&) = delete;

    int poll(int timeout_ms, std::vector<Channel*>* active_channels);
    void updateChannel(Channel* channel);
    void removeChannel(Channel* channel);

    std::size_t channelCount() const { return channels_.size(); }
    const PollerStats& stats() const { return stats_; }

private:
    static constexpr int kInitEventListSize = 16;

    void fillActiveChannels(int num_events, std::vector<Channel*>* active_channels) const;
    void update(int operation, Channel* channel);

    int epollfd_ = -1;
    std::vector<epoll_event> events_;
    std::unordered_map<int, Channel*> channels_;
    PollerStats stats_;
};

} // namespace reactor_lab
