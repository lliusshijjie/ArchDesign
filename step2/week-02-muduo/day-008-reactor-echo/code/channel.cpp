#include "channel.hpp"

#include "event_loop.hpp"

#include <cassert>
#include <poll.h>
#include <sstream>
#include <sys/epoll.h>
#include <utility>

namespace reactor_lab {

static_assert(EPOLLIN == POLLIN, "epoll uses same flag values as poll");
static_assert(EPOLLPRI == POLLPRI, "epoll uses same flag values as poll");
static_assert(EPOLLOUT == POLLOUT, "epoll uses same flag values as poll");
static_assert(EPOLLRDHUP == POLLRDHUP, "epoll uses same flag values as poll");
static_assert(EPOLLERR == POLLERR, "epoll uses same flag values as poll");
static_assert(EPOLLHUP == POLLHUP, "epoll uses same flag values as poll");

const std::uint32_t Channel::kNoneEvent = 0;
const std::uint32_t Channel::kReadEvent = POLLIN | POLLPRI;
const std::uint32_t Channel::kWriteEvent = POLLOUT;

Channel::Channel(EventLoop* loop, int fd, std::string name)
    : loop_(loop), fd_(fd), name_(std::move(name)) {}

Channel::~Channel() {
    assert(!event_handling_);
    assert(!added_to_loop_);
}

void Channel::tie(const std::shared_ptr<void>& owner) {
    tie_ = owner;
    tied_ = true;
}

void Channel::enableReading() {
    events_ |= kReadEvent;
    update();
}

void Channel::disableReading() {
    events_ &= ~kReadEvent;
    update();
}

void Channel::enableWriting() {
    events_ |= kWriteEvent;
    update();
}

void Channel::disableWriting() {
    events_ &= ~kWriteEvent;
    update();
}

void Channel::disableAll() {
    events_ = kNoneEvent;
    update();
}

void Channel::update() {
    added_to_loop_ = true;
    loop_->updateChannel(this);
}

void Channel::remove() {
    assert(isNoneEvent());
    added_to_loop_ = false;
    loop_->removeChannel(this);
}

void Channel::handleEvent() {
    if (tied_) {
        std::shared_ptr<void> guard = tie_.lock();
        if (guard) {
            handleEventWithGuard();
        } else {
            ++guarded_skip_count_;
        }
    } else {
        handleEventWithGuard();
    }
}

void Channel::handleEventWithGuard() {
    event_handling_ = true;
    ++handle_count_;

    if ((revents_ & POLLHUP) && !(revents_ & POLLIN)) {
        ++close_count_;
        if (close_callback_) {
            close_callback_();
        }
    }
    if (revents_ & (POLLERR | POLLNVAL)) {
        ++error_count_;
        if (error_callback_) {
            error_callback_();
        }
    }
    if (revents_ & (POLLIN | POLLPRI | POLLRDHUP)) {
        ++read_count_;
        if (read_callback_) {
            read_callback_();
        }
    }
    if (revents_ & POLLOUT) {
        ++write_count_;
        if (write_callback_) {
            write_callback_();
        }
    }

    event_handling_ = false;
}

std::string Channel::eventsToString(std::uint32_t ev) {
    std::ostringstream oss;
    auto append = [&](std::uint32_t mask, const char* label) {
        if (ev & mask) {
            if (oss.tellp() > 0) {
                oss << '|';
            }
            oss << label;
        }
    };
    append(POLLIN, "IN");
    append(POLLPRI, "PRI");
    append(POLLOUT, "OUT");
    append(POLLHUP, "HUP");
    append(POLLRDHUP, "RDHUP");
    append(POLLERR, "ERR");
    append(POLLNVAL, "NVAL");
    return oss.tellp() > 0 ? oss.str() : "NONE";
}

} // namespace reactor_lab
