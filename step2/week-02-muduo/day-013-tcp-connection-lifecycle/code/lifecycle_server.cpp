#include "lifecycle_server.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace lifecycle_lab {

namespace {

int createListenSocket(int port, int sock_buf_bytes) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (sock_buf_bytes > 0) {
        ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sock_buf_bytes, sizeof(sock_buf_bytes));
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = ::htons(static_cast<uint16_t>(port));
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("bind failed: ") + std::strerror(errno));
    }
    if (::listen(fd, 16) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("listen failed: ") + std::strerror(errno));
    }
    return fd;
}

} // namespace

std::string toString(ConnState state) {
    switch (state) {
    case ConnState::kConnecting:
        return "kConnecting";
    case ConnState::kConnected:
        return "kConnected";
    case ConnState::kDisconnecting:
        return "kDisconnecting";
    case ConnState::kDisconnected:
        return "kDisconnected";
    }
    return "unknown";
}

void LifecycleLog::record(std::string event, ConnState state, std::size_t output_bytes) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        steps_.push_back({std::move(event), muduo_mini::currentLinuxTid(), state, output_bytes});
    }
    cv_.notify_all();
}

std::vector<LifecycleStep> LifecycleLog::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return steps_;
}

bool LifecycleLog::waitFor(const std::string& event, int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    return cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&]() {
        for (const auto& s : steps_) {
            if (s.event == event) {
                return true;
            }
        }
        return false;
    });
}

int LifecycleLog::indexOf(const std::string& event) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (std::size_t i = 0; i < steps_.size(); ++i) {
        if (steps_[i].event == event) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

LifecycleConn::LifecycleConn(muduo_mini::IoLoop* io_loop,
                             std::string name,
                             int fd,
                             LifecycleLog* log)
    : io_loop_(io_loop),
      name_(std::move(name)),
      fd_(fd),
      log_(log),
      channel_(&io_loop->baseLoop(), fd, name_) {
    channel_.setReadCallback([this]() { handleRead(); });
    channel_.setWriteCallback([this]() { handleWrite(); });
    channel_.setCloseCallback([this]() { handleClose(); });
}

LifecycleConn::~LifecycleConn() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (log_ != nullptr) {
        log_->record("conn_dtor", state_.load(), 0);
    }
}

void LifecycleConn::connectEstablished() {
    assert(io_loop_->isInLoopThread());
    state_.store(ConnState::kConnected);
    channel_.tie(shared_from_this());
    channel_.enableReading();
    if (log_ != nullptr) {
        log_->record("established", state_.load(), output_.readableBytes());
    }
    if (connection_cb_) {
        connection_cb_(shared_from_this());
    }
}

void LifecycleConn::connectDestroyed() {
    assert(io_loop_->isInLoopThread());
    if (destroyed_) {
        return;
    }
    destroyed_ = true;
    if (state_.load() != ConnState::kDisconnected) {
        state_.store(ConnState::kDisconnected);
        if (!channel_.isNoneEvent()) {
            channel_.disableAll();
        }
        if (connection_cb_) {
            connection_cb_(shared_from_this());
        }
    }
    if (channel_.index() != reactor_lab::Channel::kNew) {
        if (!channel_.isNoneEvent()) {
            channel_.disableAll();
        }
        channel_.remove();
    }
    if (log_ != nullptr) {
        log_->record("connect_destroyed_removed", state_.load(), output_.readableBytes());
    }
    if (destroy_cb_) {
        destroy_cb_();
    }
}

bool LifecycleConn::send(std::string_view data) {
    if (state_.load() != ConnState::kConnected) {
        ++ignored_sends_;
        return false;
    }
    if (data.empty()) {
        return true;
    }
    if (io_loop_->isInLoopThread()) {
        sendInLoop(std::string(data));
    } else {
        io_loop_->runInLoop([self = shared_from_this(), buf = std::string(data)]() mutable {
            self->sendInLoop(std::move(buf));
        });
    }
    return true;
}

void LifecycleConn::sendInLoop(std::string data) {
    assert(io_loop_->isInLoopThread());
    if (state_.load() == ConnState::kDisconnected || fd_ < 0) {
        ++ignored_sends_;
        return;
    }

    ssize_t nwrote = 0;
    std::size_t remaining = data.size();
    bool fault_error = false;
    if (!channel_.isWriting() && output_.readableBytes() == 0) {
        nwrote = ::write(fd_, data.data(), data.size());
        if (nwrote >= 0) {
            remaining = data.size() - static_cast<std::size_t>(nwrote);
        } else {
            nwrote = 0;
            if (errno == EPIPE || errno == ECONNRESET) {
                fault_error = true;
            }
        }
    }

    if (!fault_error && remaining > 0) {
        output_.append(data.data() + nwrote, remaining);
        if (!channel_.isWriting()) {
            channel_.enableWriting();
        }
    }
}

void LifecycleConn::shutdown() {
    ConnState expected = ConnState::kConnected;
    if (state_.compare_exchange_strong(expected, ConnState::kDisconnecting)) {
        io_loop_->runInLoop([self = shared_from_this()]() { self->shutdownInLoop(); });
    }
}

void LifecycleConn::shutdownInLoop() {
    assert(io_loop_->isInLoopThread());
    if (log_ != nullptr) {
        log_->record("shutdown_in_loop", state_.load(), output_.readableBytes());
    }
    if (!channel_.isWriting() && fd_ >= 0) {
        ::shutdown(fd_, SHUT_WR);
        if (log_ != nullptr) {
            log_->record("shutdown_write", state_.load(), output_.readableBytes());
        }
    }
}

void LifecycleConn::handleRead() {
    assert(io_loop_->isInLoopThread());
    char buf[4096];
    std::string data;
    bool eof = false;
    while (true) {
        const ssize_t n = ::read(fd_, buf, sizeof(buf));
        if (n > 0) {
            data.append(buf, static_cast<std::size_t>(n));
        } else if (n == 0) {
            eof = true;
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            eof = true;
            break;
        }
    }

    if (!data.empty() && message_cb_) {
        message_cb_(shared_from_this(), data);
    }
    if (eof) {
        if (log_ != nullptr) {
            log_->record("peer_eof", state_.load(), output_.readableBytes());
        }
        handleClose();
    }
}

void LifecycleConn::handleWrite() {
    assert(io_loop_->isInLoopThread());
    if (!channel_.isWriting() || output_.readableBytes() == 0 || fd_ < 0) {
        return;
    }
    const ssize_t n = ::write(fd_, output_.peek(), output_.readableBytes());
    if (n > 0) {
        output_.retrieve(static_cast<std::size_t>(n));
        if (output_.readableBytes() == 0) {
            channel_.disableWriting();
            if (state_.load() == ConnState::kDisconnecting) {
                ::shutdown(fd_, SHUT_WR);
                if (log_ != nullptr) {
                    log_->record("shutdown_write_after_drain", state_.load(), 0);
                }
            }
        }
    }
}

void LifecycleConn::handleClose() {
    assert(io_loop_->isInLoopThread());
    if (state_.load() == ConnState::kDisconnected) {
        return;
    }
    state_.store(ConnState::kDisconnected);
    channel_.disableAll();
    if (log_ != nullptr) {
        log_->record("handle_close_disabled", state_.load(), output_.readableBytes());
    }
    const LifecycleConnPtr guard(shared_from_this());
    if (connection_cb_) {
        connection_cb_(guard);
    }
    if (close_cb_) {
        close_cb_(guard);
    }
}

LifecycleServer::LifecycleServer(muduo_mini::IoLoop* base_loop,
                                 int port,
                                 int sock_buf_bytes,
                                 LifecycleLog* log)
    : base_loop_(base_loop),
      sock_buf_bytes_(sock_buf_bytes),
      log_(log),
      listen_fd_(createListenSocket(port, sock_buf_bytes)),
      accept_channel_(&base_loop->baseLoop(), listen_fd_, "acceptor"),
      pool_(base_loop) {
    accept_channel_.setReadCallback([this]() { handleAccept(); });
}

LifecycleServer::~LifecycleServer() {
    assert(base_loop_->isInLoopThread());
    if (accept_channel_.index() != reactor_lab::Channel::kNew) {
        if (!accept_channel_.isNoneEvent()) {
            accept_channel_.disableAll();
        }
        accept_channel_.remove();
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }

    base_loop_->drainPending();

    std::map<std::string, LifecycleConnPtr> remaining;
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        remaining.swap(connections_);
    }
    for (auto& [_, conn] : remaining) {
        conn->ioLoop()->runInLoop([conn]() { conn->connectDestroyed(); });
    }
    remaining.clear();
    base_loop_->drainPending();

    std::unique_lock<std::mutex> lock(live_mu_);
    live_cv_.wait(lock, [this]() { return live_connections_ == 0; });
    lock.unlock();

    pool_.stop();
}

void LifecycleServer::start() {
    pool_.start({});
    accept_channel_.enableReading();
}

std::size_t LifecycleServer::connectionMapSize() const {
    std::lock_guard<std::mutex> lock(map_mu_);
    return connections_.size();
}

void LifecycleServer::handleAccept() {
    assert(base_loop_->isInLoopThread());
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    const int conn_fd = ::accept4(
        listen_fd_, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (conn_fd < 0) {
        return;
    }
    if (sock_buf_bytes_ > 0) {
        ::setsockopt(conn_fd, SOL_SOCKET, SO_SNDBUF, &sock_buf_bytes_, sizeof(sock_buf_bytes_));
    }

    const std::string conn_name = "conn#" + std::to_string(++next_conn_id_);
    muduo_mini::IoLoop* io_loop = pool_.getNextLoop();
    auto conn = std::make_shared<LifecycleConn>(io_loop, conn_name, conn_fd, log_);
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        connections_[conn_name] = conn;
    }
    {
        std::lock_guard<std::mutex> lock(live_mu_);
        ++live_connections_;
    }

    conn->setConnectionCallback(connection_cb_);
    conn->setMessageCallback(message_cb_);
    conn->setCloseCallback([this](const LifecycleConnPtr& c) { removeConnection(c); });
    conn->setDestroyCallback([this]() {
        std::lock_guard<std::mutex> lock(live_mu_);
        --live_connections_;
        live_cv_.notify_all();
    });

    io_loop->runInLoop([conn]() { conn->connectEstablished(); });
}

void LifecycleServer::removeConnection(const LifecycleConnPtr& conn) {
    base_loop_->runInLoop([this, conn]() { removeConnectionInLoop(conn); });
}

void LifecycleServer::removeConnectionInLoop(const LifecycleConnPtr& conn) {
    assert(base_loop_->isInLoopThread());
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        connections_.erase(conn->name());
    }
    if (log_ != nullptr) {
        log_->record("map_erased", conn->state(), conn->outputBytes());
    }
    conn->ioLoop()->queueInLoop([conn]() { conn->connectDestroyed(); });
}

} // namespace lifecycle_lab
