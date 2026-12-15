#include "proxy_worker.hpp"
#include "proxy_session.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <memory>
#include <sstream>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace {

void setNonBlock(int fd)
{
    const int f = ::fcntl(fd, F_GETFL, 0);
    if (f >= 0) {
        ::fcntl(fd, F_SETFL, f | O_NONBLOCK);
    }
}

void logWorkerAtomic(const std::string& line)
{
    const std::string msg = line + "\n";
    const char* p = msg.data();
    std::size_t rem = msg.size();
    while (rem > 0) {
        const ssize_t n = ::write(STDOUT_FILENO, p, rem);
        if (n > 0) {
            p += n;
            rem -= static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

class WorkerLoop {
public:
    WorkerLoop(int listen_fd,
               int channel_fd,
               int ready_write_fd,
               std::uint32_t gen,
               ProxyConfig cfg)
        : listen_fd_(listen_fd)
        , channel_fd_(channel_fd)
        , ready_write_fd_(ready_write_fd)
        , gen_(gen)
        , cfg_(std::move(cfg))
    {
    }

    int run()
    {
        ::signal(SIGPIPE, SIG_IGN);
        ::signal(SIGHUP, SIG_IGN);
        ::signal(SIGQUIT, SIG_IGN);
        setNonBlock(listen_fd_);
        setNonBlock(channel_fd_);

        epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ < 0) {
            return 1;
        }
        if (!addFd(channel_fd_, EPOLLIN) || !addFd(listen_fd_, EPOLLIN)) {
            ::close(epoll_fd_);
            return 1;
        }

        EpollHooks hooks;
        hooks.add_fd = [this](int fd, std::uint32_t m) { return addFd(fd, m); };
        hooks.mod_fd = [this](int fd, std::uint32_t m) { return modFd(fd, m); };
        hooks.register_fd = [this](int fd, const std::shared_ptr<ProxyConn>& c) {
            fd_to_conn_[fd] = c;
        };
        hooks.close_upstream = [this](const std::shared_ptr<ProxyConn>& c) { closeUpstream(c); };
        hooks.remove_conn = [this](const std::shared_ptr<ProxyConn>& c) { removeConn(c); };
        ProxySessionOps session_ops(gen_, cfg_, hooks);

        const char ready = 'R';
        while (::write(ready_write_fd_, &ready, 1) < 0 && errno == EINTR) {
        }
        ::close(ready_write_fd_);
        ready_write_fd_ = -1;

        {
            std::ostringstream oss;
            oss << "[worker gen=" << gen_ << " pid=" << ::getpid()
                << " config=" << cfg_.version << "] ready and polling listen_fd";
            logWorkerAtomic(oss.str());
        }

        std::vector<epoll_event> events(64);
        while (!terminate_now_) {
            int timeout_ms = 50;
            if (exiting_) {
                const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(
                    shutdown_deadline_ - std::chrono::steady_clock::now()).count();
                timeout_ms = remain <= 0 ? 0 : static_cast<int>(std::min<long long>(remain, 50));
            }
            const int n = ::epoll_wait(epoll_fd_, events.data(), static_cast<int>(events.size()), timeout_ms);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            for (int i = 0; i < n; ++i) {
                if (events[i].data.fd == channel_fd_) {
                    handleChannel();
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
                    continue;
                }
                auto it = fd_to_conn_.find(fd);
                if (it == fd_to_conn_.end()) {
                    continue;
                }
                std::shared_ptr<ProxyConn> conn = it->second;
                if (fd == conn->client_fd) {
                    session_ops.handleClientFd(conn, events[i].events);
                } else if (fd == conn->upstream_fd) {
                    session_ops.handleUpstreamFd(conn, events[i].events);
                }
            }
            if (checkExitingCompletion()) {
                break;
            }
        }
        cleanupWorkerFds();
        return 0;
    }

private:
    bool addFd(int fd, std::uint32_t ev_mask)
    {
        epoll_event ev{};
        ev.events = ev_mask;
        ev.data.fd = fd;
        return ::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, fd, &ev) == 0;
    }

    bool modFd(int fd, std::uint32_t ev_mask)
    {
        epoll_event ev{};
        ev.events = ev_mask;
        ev.data.fd = fd;
        return ::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &ev) == 0;
    }

    void closeUpstream(const std::shared_ptr<ProxyConn>& conn)
    {
        if (conn->upstream_fd >= 0) {
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, conn->upstream_fd, nullptr);
            ::close(conn->upstream_fd);
            fd_to_conn_.erase(conn->upstream_fd);
            conn->upstream_fd = -1;
        }
    }

    void removeConn(const std::shared_ptr<ProxyConn>& conn)
    {
        closeUpstream(conn);
        if (conn->client_fd >= 0) {
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, conn->client_fd, nullptr);
            ::close(conn->client_fd);
            fd_to_conn_.erase(conn->client_fd);
            conn->client_fd = -1;
        }
        conn->spill.cleanup();
        conns_.erase(std::remove(conns_.begin(), conns_.end(), conn), conns_.end());
    }

    void closeAllConns()
    {
        auto copy = conns_;
        for (const auto& c : copy) {
            removeConn(c);
        }
    }

    bool checkExitingCompletion()
    {
        if (!exiting_) {
            return false;
        }
        if (conns_.empty()) {
            std::ostringstream oss;
            oss << "[worker gen=" << gen_ << " pid=" << ::getpid()
                << "] all active proxy connections drained, exiting cleanly";
            logWorkerAtomic(oss.str());
            return true;
        }
        if (std::chrono::steady_clock::now() >= shutdown_deadline_) {
            std::ostringstream oss;
            oss << "[worker gen=" << gen_ << " pid=" << ::getpid()
                << "] worker_shutdown_timeout reached with " << conns_.size()
                << " active connections, tearing down";
            logWorkerAtomic(oss.str());
            closeAllConns();
            return true;
        }
        return false;
    }

    void cleanupWorkerFds()
    {
        if (listen_fd_ >= 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
        closeAllConns();
        if (channel_fd_ >= 0) {
            ::close(channel_fd_);
            channel_fd_ = -1;
        }
        if (epoll_fd_ >= 0) {
            ::close(epoll_fd_);
            epoll_fd_ = -1;
        }
    }

    void handleChannel()
    {
        ProxyControlMsg msg{};
        while (true) {
            const ssize_t n = ::recv(channel_fd_, &msg, sizeof(msg), 0);
            if (n != static_cast<ssize_t>(sizeof(msg))) {
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                break;
            }
            const auto cmd = static_cast<ProxyControlCmd>(msg.cmd);
            if (cmd == ProxyControlCmd::kQuit) {
                if (listen_fd_ >= 0) {
                    ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, listen_fd_, nullptr);
                    ::close(listen_fd_);
                    listen_fd_ = -1;
                }
                if (!exiting_) {
                    exiting_ = true;
                    shutdown_deadline_ = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(cfg_.worker_shutdown_timeout_ms);
                }
                std::ostringstream oss;
                oss << "[worker gen=" << gen_ << " pid=" << ::getpid()
                    << "] CMD_QUIT received: closed listen_fd, active_conns=" << conns_.size();
                logWorkerAtomic(oss.str());

                ProxyControlMsg ack{};
                ack.cmd = static_cast<std::uint32_t>(ProxyControlCmd::kAckExiting);
                ack.generation = gen_;
                ack.pid = ::getpid();
                ack.active_conns = static_cast<std::uint32_t>(conns_.size());
                while (::send(channel_fd_, &ack, sizeof(ack), MSG_NOSIGNAL) < 0 && errno == EINTR) {
                }
            } else if (cmd == ProxyControlCmd::kTerminate) {
                terminate_now_ = true;
                return;
            }
        }
    }

    void handleAccept()
    {
        while (!exiting_ && listen_fd_ >= 0) {
            const int cfd = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (cfd < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            int snd = 4096;
            ::setsockopt(cfd, SOL_SOCKET, SO_SNDBUF, &snd, sizeof(snd));
            if (!addFd(cfd, EPOLLIN | EPOLLRDHUP)) {
                ::close(cfd);
                continue;
            }
            auto conn = std::make_shared<ProxyConn>(cfd, cfg_.max_temp_file_size);
            fd_to_conn_[cfd] = conn;
            conns_.push_back(std::move(conn));
        }
    }

    int listen_fd_ = -1;
    int channel_fd_ = -1;
    int ready_write_fd_ = -1;
    int epoll_fd_ = -1;
    std::uint32_t gen_ = 0;
    ProxyConfig cfg_;
    bool exiting_ = false;
    bool terminate_now_ = false;
    std::chrono::steady_clock::time_point shutdown_deadline_;
    std::vector<std::shared_ptr<ProxyConn>> conns_;
    std::unordered_map<int, std::shared_ptr<ProxyConn>> fd_to_conn_;
};

} // namespace

ProxyWorker::ProxyWorker(int listen_fd,
                         int channel_fd,
                         int ready_write_fd,
                         std::uint32_t generation,
                         ProxyConfig config)
    : listen_fd_(listen_fd)
    , channel_fd_(channel_fd)
    , ready_write_fd_(ready_write_fd)
    , generation_(generation)
    , config_(std::move(config))
{
}

int ProxyWorker::run()
{
    WorkerLoop loop(listen_fd_, channel_fd_, ready_write_fd_, generation_, std::move(config_));
    return loop.run();
}
