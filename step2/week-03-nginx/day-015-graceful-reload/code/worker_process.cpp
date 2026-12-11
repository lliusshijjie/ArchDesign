#include "worker_process.hpp"
#include "control_channel.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <netinet/in.h>
#include <sstream>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

bool addEpollFd(int epoll_fd, int fd, std::uint32_t events)
{
    epoll_event ev{};
    ev.events = events;
    ev.data.fd = fd;
    return ::epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev) == 0;
}

void logWorkerLine(const std::string& line)
{
    std::string msg = line + "\n";
    const char* ptr = msg.data();
    std::size_t rem = msg.size();
    while (rem > 0) {
        const ssize_t n = ::write(STDOUT_FILENO, ptr, rem);
        if (n > 0) {
            ptr += n;
            rem -= static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

} // namespace

WorkerProcess::WorkerProcess(int listen_fd,
                             int channel_fd,
                             int ready_write_fd,
                             std::uint32_t generation,
                             WorkerConfig config)
    : listen_fd_(listen_fd)
    , channel_fd_(channel_fd)
    , ready_write_fd_(ready_write_fd)
    , generation_(generation)
    , config_(std::move(config))
{
}

int WorkerProcess::run()
{
    ::signal(SIGPIPE, SIG_IGN);
    ::signal(SIGHUP, SIG_IGN);
    ::signal(SIGQUIT, SIG_IGN);

    setNonBlocking(listen_fd_);
    setNonBlocking(channel_fd_);

    epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd_ < 0) {
        return 1;
    }

    if (!addEpollFd(epoll_fd_, channel_fd_, EPOLLIN) ||
        !addEpollFd(epoll_fd_, listen_fd_, EPOLLIN)) {
        ::close(epoll_fd_);
        return 1;
    }

    const char ready = 'R';
    while (::write(ready_write_fd_, &ready, 1) < 0 && errno == EINTR) {
    }
    ::close(ready_write_fd_);
    ready_write_fd_ = -1;

    {
        std::ostringstream oss;
        oss << "[worker gen=" << generation_ << " pid=" << ::getpid()
            << " config=" << config_.version << "] started and polling listen_fd";
        logWorkerLine(oss.str());
    }

    std::vector<epoll_event> events(64);
    while (!terminate_now_) {
        const auto now = std::chrono::steady_clock::now();
        const int timeout_ms = computePollTimeoutMs(now);
        const int n = ::epoll_wait(epoll_fd_, events.data(), static_cast<int>(events.size()), timeout_ms);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        // Process master control channel first so CMD_QUIT stops accepting promptly.
        for (int i = 0; i < n; ++i) {
            if (events[i].data.fd == channel_fd_) {
                handleChannelReadable();
            }
        }
        if (terminate_now_) {
            break;
        }

        for (int i = 0; i < n; ++i) {
            const int fd = events[i].data.fd;
            if (fd == channel_fd_) {
                continue;
            }
            if (fd == listen_fd_) {
                if (!exiting_) {
                    handleAccept();
                }
            } else {
                handleClientEvent(fd, events[i].events);
            }
        }

        const auto after_io = std::chrono::steady_clock::now();
        flushDueSlowResponses(after_io);

        if (exiting_) {
            if (conns_.empty()) {
                std::ostringstream oss;
                oss << "[worker gen=" << generation_ << " pid=" << ::getpid()
                    << "] all in-flight requests drained, exiting cleanly";
                logWorkerLine(oss.str());
                break;
            }
            if (after_io >= shutdown_deadline_) {
                std::ostringstream oss;
                oss << "[worker gen=" << generation_ << " pid=" << ::getpid()
                    << "] worker_shutdown_timeout reached with " << conns_.size()
                    << " active connections, closing remaining sockets";
                logWorkerLine(oss.str());
                closeAllClients();
                break;
            }
        }
    }

    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    closeAllClients();
    if (channel_fd_ >= 0) {
        ::close(channel_fd_);
        channel_fd_ = -1;
    }
    if (epoll_fd_ >= 0) {
        ::close(epoll_fd_);
        epoll_fd_ = -1;
    }
    return 0;
}

void WorkerProcess::handleChannelReadable()
{
    ControlMsg msg{};
    while (recvControlMsg(channel_fd_, msg)) {
        const auto cmd = static_cast<ControlCmd>(msg.cmd);
        if (cmd == ControlCmd::kQuit) {
            if (listen_fd_ >= 0) {
                ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, listen_fd_, nullptr);
                ::close(listen_fd_);
                listen_fd_ = -1;
            }
            if (!exiting_) {
                exiting_ = true;
                shutdown_deadline_ = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(config_.worker_shutdown_timeout_ms);
            }
            {
                std::ostringstream oss;
                oss << "[worker gen=" << generation_ << " pid=" << ::getpid()
                    << "] CMD_QUIT received: closed listen_fd, active_conns="
                    << conns_.size();
                logWorkerLine(oss.str());
            }

            ControlMsg ack{};
            ack.cmd = static_cast<std::uint32_t>(ControlCmd::kAckExiting);
            ack.generation = generation_;
            ack.pid = ::getpid();
            ack.active_conns = static_cast<std::uint32_t>(conns_.size());
            sendControlMsg(channel_fd_, ack);
        } else if (cmd == ControlCmd::kTerminate) {
            terminate_now_ = true;
            return;
        }
    }
}

void WorkerProcess::handleAccept()
{
    while (!exiting_ && listen_fd_ >= 0) {
        sockaddr_in peer{};
        socklen_t peer_len = sizeof(peer);
        const int client_fd = ::accept4(
            listen_fd_,
            reinterpret_cast<sockaddr*>(&peer),
            &peer_len,
            SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (client_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            break;
        }

        if (!addEpollFd(epoll_fd_, client_fd, EPOLLIN)) {
            ::close(client_fd);
            continue;
        }
        ClientConn conn;
        conn.fd = client_fd;
        conns_.emplace(client_fd, std::move(conn));
    }
}

void WorkerProcess::handleClientEvent(int fd, std::uint32_t events)
{
    auto it = conns_.find(fd);
    if (it == conns_.end()) {
        return;
    }

    if (events & EPOLLIN) {
        char buf[1024];
        bool closed = false;
        while (true) {
            const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
            if (n > 0) {
                it->second.read_buf.append(buf, static_cast<std::size_t>(n));
            } else if (n == 0) {
                closed = true;
                break;
            } else {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                closed = true;
                break;
            }
        }
        processClientBuffer(fd);
        if (closed && conns_.find(fd) != conns_.end()) {
            closeClient(fd);
            return;
        }
    }

    if ((events & (EPOLLERR | EPOLLHUP)) && conns_.find(fd) != conns_.end()) {
        closeClient(fd);
    }
}

void WorkerProcess::processClientBuffer(int fd)
{
    auto it = conns_.find(fd);
    if (it == conns_.end()) {
        return;
    }

    const std::size_t nl = it->second.read_buf.find('\n');
    if (nl == std::string::npos) {
        return;
    }

    std::string line = it->second.read_buf.substr(0, nl);
    it->second.read_buf.erase(0, nl + 1);
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    if (line == "GET /fast") {
        std::ostringstream oss;
        oss << "OK gen=" << generation_ << " pid=" << ::getpid()
            << " config=" << config_.version << " path=/fast\n";
        const std::string reply = oss.str();
        writeAll(fd, reply.data(), reply.size());
        closeClient(fd);
        return;
    }

    const std::string slow_prefix = "GET /slow ";
    if (line.rfind(slow_prefix, 0) == 0) {
        int delay_ms = 100;
        try {
            delay_ms = std::max(0, std::stoi(line.substr(slow_prefix.size())));
        } catch (...) {
            delay_ms = 100;
        }
        std::ostringstream oss;
        oss << "ACCEPTED gen=" << generation_ << " pid=" << ::getpid()
            << " config=" << config_.version << "\n";
        const std::string accepted = oss.str();
        if (!writeAll(fd, accepted.data(), accepted.size())) {
            closeClient(fd);
            return;
        }
        it->second.slow_pending = true;
        it->second.reply_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(delay_ms);
        return;
    }

    const std::string err = "ERR unknown_request\n";
    writeAll(fd, err.data(), err.size());
    closeClient(fd);
}

void WorkerProcess::closeClient(int fd)
{
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
    ::close(fd);
    conns_.erase(fd);
}

void WorkerProcess::flushDueSlowResponses(std::chrono::steady_clock::time_point now)
{
    std::vector<int> done_fds;
    for (const auto& entry : conns_) {
        if (entry.second.slow_pending && now >= entry.second.reply_at) {
            done_fds.push_back(entry.first);
        }
    }
    for (int fd : done_fds) {
        std::ostringstream oss;
        oss << "DONE gen=" << generation_ << " pid=" << ::getpid()
            << " config=" << config_.version << "\n";
        const std::string done = oss.str();
        writeAll(fd, done.data(), done.size());
        closeClient(fd);
    }
}

int WorkerProcess::computePollTimeoutMs(std::chrono::steady_clock::time_point now) const
{
    int timeout_ms = 50;
    auto clampDeadline = [&](std::chrono::steady_clock::time_point deadline) {
        const auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int clamped = diff <= 0 ? 0 : static_cast<int>(diff);
        if (clamped < timeout_ms) {
            timeout_ms = clamped;
        }
    };

    for (const auto& entry : conns_) {
        if (entry.second.slow_pending) {
            clampDeadline(entry.second.reply_at);
        }
    }
    if (exiting_) {
        clampDeadline(shutdown_deadline_);
    }
    return timeout_ms;
}

void WorkerProcess::closeAllClients()
{
    for (const auto& entry : conns_) {
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, entry.first, nullptr);
        ::close(entry.first);
    }
    conns_.clear();
}
