#include "framed_echo_conn.hpp"

#include "framed_echo_server.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace framed_echo {

namespace {

std::string buildFramePacket(const std::string& payload) {
    std::string packet(sizeof(uint32_t) + payload.size(), '\0');
    const uint32_t be_len = ::htonl(static_cast<uint32_t>(payload.size()));
    std::memcpy(packet.data(), &be_len, sizeof(be_len));
    if (!payload.empty()) {
        std::memcpy(packet.data() + sizeof(be_len), payload.data(), payload.size());
    }
    return packet;
}

} // namespace

FramedEchoConn::FramedEchoConn(muduo_mini::IoLoop* io_loop,
                               std::string name,
                               int fd,
                               ServerConfig cfg,
                               FramedEchoServer* owner)
    : io_loop_(io_loop),
      name_(std::move(name)),
      fd_(fd),
      cfg_(cfg),
      owner_(owner),
      channel_(&io_loop->baseLoop(), fd, name_),
      codec_([this](const std::string& payload) { echoFrame(payload); }) {
    channel_.setReadCallback([this]() { handleRead(); });
    channel_.setWriteCallback([this]() { handleWrite(); });
    channel_.setCloseCallback([this]() { handleClose(); });
}

FramedEchoConn::~FramedEchoConn() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    owner_->onDestroyed(name_);
}

void FramedEchoConn::connectEstablished() {
    assert(io_loop_->isInLoopThread());
    connected_ = true;
    channel_.tie(shared_from_this());
    channel_.enableReading();
    owner_->onEstablished(name_, muduo_mini::currentLinuxTid());
}

void FramedEchoConn::handleRead() {
    assert(io_loop_->isInLoopThread());
    int saved_errno = 0;
    const ssize_t n = input_.readFd(fd_, &saved_errno);
    if (n > 0) {
        codec_.onMessage(&input_, [this]() { ::shutdown(fd_, SHUT_WR); });
    } else if (n == 0 || (saved_errno != EAGAIN && saved_errno != EWOULDBLOCK)) {
        pending_bytes_at_close_ = output_.readableBytes();
        handleClose();
    }
}

void FramedEchoConn::echoFrame(const std::string& payload) {
    if (!connected_) {
        return;
    }
    ++frames_echoed_;
    sendInLoop(buildFramePacket(payload));
}

void FramedEchoConn::sendInLoop(std::string packet) {
    assert(io_loop_->isInLoopThread());
    if (!connected_ || fd_ < 0 || packet.empty()) {
        return;
    }

    ssize_t nwrote = 0;
    std::size_t remaining = packet.size();
    bool fault_error = false;
    if (!channel_.isWriting() && output_.readableBytes() == 0) {
        nwrote = ::write(fd_, packet.data(), packet.size());
        if (nwrote >= 0) {
            remaining = packet.size() - static_cast<std::size_t>(nwrote);
        } else {
            nwrote = 0;
            if (errno == EPIPE || errno == ECONNRESET) {
                fault_error = true;
            }
        }
    }

    if (fault_error) {
        pending_bytes_at_close_ = output_.readableBytes();
        handleClose();
        return;
    }

    if (remaining > 0) {
        const std::size_t old_len = output_.readableBytes();
        if (old_len < cfg_.high_water_mark && old_len + remaining >= cfg_.high_water_mark) {
            ++high_water_hits_;
        }
        output_.append(packet.data() + nwrote, remaining);
        if (cfg_.max_output_bytes > 0 && output_.readableBytes() >= cfg_.max_output_bytes) {
            closed_by_cap_ = true;
            pending_bytes_at_close_ = output_.readableBytes();
            owner_->onProgress(name_,
                               frames_echoed_,
                               output_.readableBytes(),
                               output_.peakBytes(),
                               high_water_hits_);
            handleClose();
            return;
        }
        if (!channel_.isWriting()) {
            channel_.enableWriting();
        }
    }

    owner_->onProgress(name_,
                       frames_echoed_,
                       output_.readableBytes(),
                       output_.peakBytes(),
                       high_water_hits_);
}

void FramedEchoConn::handleWrite() {
    assert(io_loop_->isInLoopThread());
    if (!connected_ || !channel_.isWriting() || output_.readableBytes() == 0 || fd_ < 0) {
        return;
    }
    const ssize_t n = ::write(fd_, output_.peek(), output_.readableBytes());
    if (n > 0) {
        output_.retrieve(static_cast<std::size_t>(n));
        if (output_.readableBytes() == 0) {
            channel_.disableWriting();
        }
        owner_->onProgress(name_,
                           frames_echoed_,
                           output_.readableBytes(),
                           output_.peakBytes(),
                           high_water_hits_);
    } else if (n < 0 && (errno == EPIPE || errno == ECONNRESET)) {
        pending_bytes_at_close_ = output_.readableBytes();
        handleClose();
    }
}

void FramedEchoConn::handleClose() {
    assert(io_loop_->isInLoopThread());
    if (!connected_) {
        return;
    }
    connected_ = false;
    channel_.disableAll();
    owner_->onClosed(name_, pending_bytes_at_close_, closed_by_cap_);
    owner_->removeConnection(shared_from_this());
}

void FramedEchoConn::connectDestroyed() {
    assert(io_loop_->isInLoopThread());
    if (destroyed_) {
        return;
    }
    destroyed_ = true;
    connected_ = false;
    if (channel_.index() != reactor_lab::Channel::kNew) {
        if (!channel_.isNoneEvent()) {
            channel_.disableAll();
        }
        channel_.remove();
    }
    owner_->onChannelRemoved(name_);
}

} // namespace framed_echo
