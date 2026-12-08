#include "mini_tcp_server.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace muduo_mini {

namespace {

int createListenSocket(int port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = ::htons(static_cast<uint16_t>(port));
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("bind failed: ") + std::strerror(errno));
    }
    if (::listen(fd, 64) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("listen failed: ") + std::strerror(errno));
    }
    return fd;
}

} // namespace

MiniTcpConnection::MiniTcpConnection(IoLoop* io_loop, std::string name, int fd)
    : io_loop_(io_loop),
      name_(std::move(name)),
      fd_(fd),
      channel_(&io_loop->baseLoop(), fd, name_) {
    channel_.setReadCallback([this]() { handleRead(); });
    channel_.setWriteCallback([this]() { handleWrite(); });
    channel_.setCloseCallback([this]() { handleClose(); });
}

MiniTcpConnection::~MiniTcpConnection() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

void MiniTcpConnection::connectEstablished() {
    assert(io_loop_->isInLoopThread());
    connected_ = true;
    channel_.tie(shared_from_this());
    channel_.enableReading();
    if (connection_cb_) {
        connection_cb_(shared_from_this());
    }
}

void MiniTcpConnection::connectDestroyed() {
    assert(io_loop_->isInLoopThread());
    if (destroyed_) {
        return;
    }
    destroyed_ = true;
    if (connected_) {
        connected_ = false;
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
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (destroy_cb_) {
        destroy_cb_();
    }
}

void MiniTcpConnection::send(const std::string& data) {
    if (!connected_ || data.empty()) {
        return;
    }
    if (io_loop_->isInLoopThread()) {
        sendInLoop(data);
    } else {
        io_loop_->runInLoop([self = shared_from_this(), data]() { self->sendInLoop(data); });
    }
}

void MiniTcpConnection::sendInLoop(const std::string& data) {
    assert(io_loop_->isInLoopThread());
    if (!connected_ || fd_ < 0) {
        return;
    }

    ssize_t nwrote = 0;
    std::size_t remaining = data.size();
    if (!channel_.isWriting() && out_buf_.empty()) {
        nwrote = ::write(fd_, data.data(), data.size());
        if (nwrote >= 0) {
            remaining = data.size() - static_cast<std::size_t>(nwrote);
        } else {
            nwrote = 0;
        }
    }
    if (remaining > 0) {
        out_buf_.append(data.data() + nwrote, remaining);
        if (!channel_.isWriting()) {
            channel_.enableWriting();
        }
    }
}

void MiniTcpConnection::handleRead() {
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
        handleClose();
    }
}

void MiniTcpConnection::handleWrite() {
    assert(io_loop_->isInLoopThread());
    if (!channel_.isWriting() || out_buf_.empty() || fd_ < 0) {
        return;
    }
    const ssize_t n = ::write(fd_, out_buf_.data(), out_buf_.size());
    if (n > 0) {
        out_buf_.erase(0, static_cast<std::size_t>(n));
        if (out_buf_.empty()) {
            channel_.disableWriting();
        }
    }
}

void MiniTcpConnection::handleClose() {
    assert(io_loop_->isInLoopThread());
    if (!connected_) {
        return;
    }
    connected_ = false;
    channel_.disableAll();
    const MiniTcpConnectionPtr guard(shared_from_this());
    if (connection_cb_) {
        connection_cb_(guard);
    }
    if (close_cb_) {
        close_cb_(guard);
    }
}

MiniTcpServer::MiniTcpServer(IoLoop* base_loop, int port, std::string name)
    : base_loop_(base_loop),
      name_(std::move(name)),
      listen_fd_(createListenSocket(port)),
      accept_channel_(&base_loop->baseLoop(), listen_fd_, "acceptor"),
      pool_(base_loop) {
    accept_channel_.setReadCallback([this]() { handleAccept(); });
}

MiniTcpServer::~MiniTcpServer() {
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

    for (auto& [_, conn] : connections_) {
        conn->ioLoop()->runInLoop([conn]() { conn->connectDestroyed(); });
    }
    connections_.clear();
    base_loop_->drainPending();

    std::unique_lock<std::mutex> lock(live_mu_);
    live_cv_.wait(lock, [this]() { return live_connections_ == 0; });
    lock.unlock();

    pool_.stop();
}

void MiniTcpServer::start() {
    pool_.start(thread_init_cb_);
    accept_channel_.enableReading();
}

void MiniTcpServer::handleAccept() {
    assert(base_loop_->isInLoopThread());
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    const int conn_fd = ::accept4(
        listen_fd_, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (conn_fd < 0) {
        return;
    }

    const std::string conn_name = name_ + "#" + std::to_string(++next_conn_id_);
    if (accept_cb_) {
        accept_cb_(conn_name);
    }

    IoLoop* io_loop = pool_.getNextLoop();
    auto conn = std::make_shared<MiniTcpConnection>(io_loop, conn_name, conn_fd);
    connections_[conn_name] = conn;
    {
        std::lock_guard<std::mutex> lock(live_mu_);
        ++live_connections_;
    }
    conn->setConnectionCallback(connection_cb_);
    conn->setMessageCallback(message_cb_);
    conn->setCloseCallback([this](const MiniTcpConnectionPtr& c) { removeConnection(c); });
    conn->setDestroyCallback([this]() {
        std::lock_guard<std::mutex> lock(live_mu_);
        --live_connections_;
        live_cv_.notify_all();
    });

    io_loop->runInLoop([conn]() { conn->connectEstablished(); });
}

void MiniTcpServer::removeConnection(const MiniTcpConnectionPtr& conn) {
    base_loop_->runInLoop([this, conn]() { removeConnectionInLoop(conn); });
}

void MiniTcpServer::removeConnectionInLoop(const MiniTcpConnectionPtr& conn) {
    assert(base_loop_->isInLoopThread());
    connections_.erase(conn->name());
    conn->ioLoop()->queueInLoop([conn]() { conn->connectDestroyed(); });
}

} // namespace muduo_mini
