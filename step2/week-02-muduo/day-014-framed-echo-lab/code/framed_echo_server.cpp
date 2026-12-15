#include "framed_echo_server.hpp"

#include "framed_echo_conn.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>

namespace framed_echo {

namespace {

int createListenSocket(int requested_port, int sock_buf_bytes, int* actual_port) {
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
    addr.sin_port = ::htons(static_cast<uint16_t>(requested_port));
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("bind failed: ") + std::strerror(errno));
    }
    if (::listen(fd, 64) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("listen failed: ") + std::strerror(errno));
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("getsockname failed: ") + std::strerror(errno));
    }
    *actual_port = ::ntohs(addr.sin_port);
    return fd;
}

} // namespace

FramedEchoServer::FramedEchoServer(muduo_mini::IoLoop* base_loop, int port, ServerConfig cfg)
    : base_loop_(base_loop),
      cfg_(cfg),
      listen_fd_(createListenSocket(port, cfg.sock_buf_bytes, &port_)),
      accept_channel_(&base_loop->baseLoop(), listen_fd_, "acceptor"),
      pool_(base_loop) {
    pool_.setThreadNum(cfg_.io_threads);
    accept_channel_.setReadCallback([this]() { handleAccept(); });
}

void FramedEchoServer::start() {
    pool_.start({});
    accept_channel_.enableReading();
}

void FramedEchoServer::handleAccept() {
    assert(base_loop_->isInLoopThread());
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    const int conn_fd = ::accept4(
        listen_fd_, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (conn_fd < 0) {
        return;
    }
    if (cfg_.sock_buf_bytes > 0) {
        ::setsockopt(conn_fd, SOL_SOCKET, SO_SNDBUF, &cfg_.sock_buf_bytes, sizeof(cfg_.sock_buf_bytes));
    }

    const std::string conn_name = "echo#" + std::to_string(++next_conn_id_);
    muduo_mini::IoLoop* io_loop = pool_.getNextLoop();
    auto conn = std::make_shared<FramedEchoConn>(io_loop, conn_name, conn_fd, cfg_, this);
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        connections_[conn_name] = conn;
    }
    {
        std::lock_guard<std::mutex> lock(live_mu_);
        ++live_connections_;
    }
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        ConnSnapshot snap;
        snap.name = conn_name;
        snap.accept_tid = base_loop_->tid();
        snaps_[conn_name] = snap;
    }

    io_loop->runInLoop([conn]() { conn->connectEstablished(); });
}

void FramedEchoServer::removeConnection(const FramedEchoConnPtr& conn) {
    base_loop_->runInLoop([this, conn]() { removeConnectionInLoop(conn); });
}

void FramedEchoServer::removeConnectionInLoop(const FramedEchoConnPtr& conn) {
    assert(base_loop_->isInLoopThread());
    {
        std::lock_guard<std::mutex> lock(map_mu_);
        connections_.erase(conn->name());
    }
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        snaps_[conn->name()].map_erased = true;
    }
    conn->ioLoop()->queueInLoop([conn]() { conn->connectDestroyed(); });
}

FramedEchoServer::~FramedEchoServer() {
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

    std::map<std::string, FramedEchoConnPtr> remaining;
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

void FramedEchoServer::onEstablished(const std::string& name, long io_tid) {
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        snaps_[name].io_tid = io_tid;
    }
    snap_cv_.notify_all();
}

void FramedEchoServer::onProgress(const std::string& name,
                                  std::size_t frames_echoed,
                                  std::size_t current_out,
                                  std::size_t peak_out,
                                  std::size_t hwm_hits) {
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        auto& snap = snaps_[name];
        snap.frames_echoed = frames_echoed;
        snap.current_output_bytes = current_out;
        snap.peak_output_bytes = std::max(snap.peak_output_bytes, peak_out);
        snap.high_water_hits = hwm_hits;
    }
    snap_cv_.notify_all();
}

void FramedEchoServer::onClosed(const std::string& name,
                                std::size_t pending_bytes,
                                bool closed_by_cap) {
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        auto& snap = snaps_[name];
        snap.pending_bytes_at_close = pending_bytes;
        snap.closed_by_cap = closed_by_cap;
    }
    snap_cv_.notify_all();
}

void FramedEchoServer::onChannelRemoved(const std::string& name) {
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        snaps_[name].channel_removed = true;
    }
    {
        std::lock_guard<std::mutex> lock(live_mu_);
        --live_connections_;
    }
    live_cv_.notify_all();
    snap_cv_.notify_all();
}

void FramedEchoServer::onDestroyed(const std::string& name) {
    {
        std::lock_guard<std::mutex> lock(snap_mu_);
        snaps_[name].destroyed = true;
    }
    snap_cv_.notify_all();
}

std::size_t FramedEchoServer::activeConnectionCount() const {
    std::lock_guard<std::mutex> lock(map_mu_);
    return connections_.size();
}

std::vector<ConnSnapshot> FramedEchoServer::snapshots() const {
    std::lock_guard<std::mutex> lock(snap_mu_);
    std::vector<ConnSnapshot> out;
    out.reserve(snaps_.size());
    for (const auto& [_, snap] : snaps_) {
        out.push_back(snap);
    }
    return out;
}

bool FramedEchoServer::waitConnCount(std::size_t count, int timeout_ms) const {
    std::unique_lock<std::mutex> lock(snap_mu_);
    return snap_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&]() {
        std::size_t established = 0;
        for (const auto& [_, snap] : snaps_) {
            if (snap.io_tid != 0) {
                ++established;
            }
        }
        return established >= count;
    });
}

bool FramedEchoServer::waitPendingBytes(const std::string& name,
                                        std::size_t min_bytes,
                                        int timeout_ms) const {
    std::unique_lock<std::mutex> lock(snap_mu_);
    return snap_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&]() {
        const auto it = snaps_.find(name);
        return it != snaps_.end() && it->second.current_output_bytes >= min_bytes;
    });
}

bool FramedEchoServer::waitConnDestroyed(const std::string& name, int timeout_ms) const {
    std::unique_lock<std::mutex> lock(snap_mu_);
    return snap_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&]() {
        const auto it = snaps_.find(name);
        return it != snaps_.end() && it->second.destroyed;
    });
}

} // namespace framed_echo
