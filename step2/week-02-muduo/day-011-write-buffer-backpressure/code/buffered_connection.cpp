#include "buffered_connection.hpp"

#include "event_loop.hpp"

#include <algorithm>
#include <cerrno>
#include <unistd.h>
#include <utility>

namespace backpressure_lab {

BufferedConnection::BufferedConnection(reactor_lab::EventLoop* loop,
                                       int fd,
                                       std::string name,
                                       std::size_t high_water_mark)
    : fd_(fd),
      high_water_mark_(high_water_mark),
      channel_(loop, fd, std::move(name)) {
    channel_.setWriteCallback([this]() { handleWrite(); });
}

BufferedConnection::~BufferedConnection() {
    forceClose();
}

void BufferedConnection::send(std::string_view data) {
    if (!connected_ || data.empty() || fd_ < 0) {
        return;
    }
    ++metrics_.send_calls;

    ssize_t nwrote = 0;
    std::size_t remaining = data.size();
    bool fault_error = false;

    // Fast path: only write directly when no bytes are already queued in outputBuffer_.
    if (!channel_.isWriting() && output_buffer_.readableBytes() == 0) {
        ++metrics_.direct_write_attempts;
        nwrote = ::write(fd_, data.data(), data.size());
        if (nwrote >= 0) {
            const std::size_t written = static_cast<std::size_t>(nwrote);
            remaining = data.size() - written;
            metrics_.total_bytes_sent += written;
            if (remaining == 0) {
                ++metrics_.direct_complete;
                if (write_complete_cb_) {
                    ++metrics_.write_complete_calls;
                    write_complete_cb_();
                }
            } else {
                ++metrics_.short_writes;
            }
        } else {
            nwrote = 0;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                ++metrics_.ewouldblock_count;
            } else if (errno == EPIPE || errno == ECONNRESET) {
                fault_error = true;
                ++metrics_.fault_errors;
            }
        }
    } else {
        ++metrics_.direct_write_skipped_while_queued;
    }

    if (!fault_error && remaining > 0) {
        const std::size_t old_len = output_buffer_.readableBytes();
        const bool crossed = (old_len + remaining >= high_water_mark_) && (old_len < high_water_mark_);
        output_buffer_.append(data.data() + nwrote, remaining);
        metrics_.peak_output_bytes = std::max(metrics_.peak_output_bytes, output_buffer_.readableBytes());
        if (!channel_.isWriting()) {
            channel_.enableWriting();
        }
        if (crossed && high_water_cb_) {
            ++metrics_.high_water_calls;
            high_water_cb_(old_len + remaining);
        }
    }
}

void BufferedConnection::handleWrite() {
    if (!connected_ || !channel_.isWriting() || fd_ < 0) {
        return;
    }
    ++metrics_.handle_write_calls;

    const std::size_t before = output_buffer_.readableBytes();
    const ssize_t n = ::write(fd_, output_buffer_.peek(), before);
    if (n > 0) {
        const std::size_t written = static_cast<std::size_t>(n);
        output_buffer_.retrieve(written);
        metrics_.total_bytes_sent += written;
        if (written < before) {
            ++metrics_.short_writes;
        }
        if (output_buffer_.readableBytes() == 0) {
            channel_.disableWriting();
            if (write_complete_cb_) {
                ++metrics_.write_complete_calls;
                write_complete_cb_();
            }
        }
    } else if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            ++metrics_.ewouldblock_count;
        } else if (errno == EPIPE || errno == ECONNRESET) {
            ++metrics_.fault_errors;
            channel_.disableWriting();
        }
    }
}

void BufferedConnection::forceClose() {
    if (!connected_ && fd_ < 0) {
        return;
    }
    connected_ = false;
    if (channel_.index() != reactor_lab::Channel::kNew) {
        if (!channel_.isNoneEvent()) {
            channel_.disableAll();
        }
        channel_.remove();
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

} // namespace backpressure_lab
