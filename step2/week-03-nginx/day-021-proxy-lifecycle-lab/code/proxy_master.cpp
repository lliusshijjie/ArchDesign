#include "proxy_master.hpp"
#include "proxy_worker.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {

void setNonBlockMaster(int fd)
{
    const int f = ::fcntl(fd, F_GETFL, 0);
    if (f >= 0) {
        ::fcntl(fd, F_SETFL, f | O_NONBLOCK);
    }
}

bool sendMsg(int fd, const ProxyControlMsg& msg)
{
    while (true) {
        const ssize_t n = ::send(fd, &msg, sizeof(msg), MSG_NOSIGNAL);
        if (n == static_cast<ssize_t>(sizeof(msg))) {
            return true;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}

bool recvMsg(int fd, ProxyControlMsg& msg)
{
    while (true) {
        const ssize_t n = ::recv(fd, &msg, sizeof(msg), 0);
        if (n == static_cast<ssize_t>(sizeof(msg))) {
            return true;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}

} // namespace

ProxyMaster::~ProxyMaster()
{
    stopAll();
}

bool ProxyMaster::createListeningSocket()
{
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        return false;
    }
    int yes = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(listen_fd_, 128) != 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    port_ = ntohs(addr.sin_port);
    return true;
}

bool ProxyMaster::start(const std::string& config_path)
{
    const ProxyConfigResult loaded = ProxyConfigStore::loadAndValidate(config_path);
    if (!loaded.ok) {
        std::cerr << "[master] initial config invalid: " << loaded.error << "\n";
        return false;
    }
    if (!createListeningSocket()) {
        return false;
    }
    active_config_ = loaded.config;
    current_generation_ = 1;
    std::cout << "[master] proxy listening 127.0.0.1:" << port_
              << " config=" << active_config_.version
              << " upstream_port=" << active_config_.upstream_port << "\n";

    for (int i = 0; i < active_config_.worker_processes; ++i) {
        if (!spawnWorker(active_config_, current_generation_)) {
            stopAll();
            return false;
        }
    }
    return true;
}

bool ProxyMaster::spawnWorker(const ProxyConfig& cfg, std::uint32_t generation)
{
    int ready_pipe[2] = {-1, -1};
    if (::pipe2(ready_pipe, O_CLOEXEC) != 0) {
        return false;
    }
    int chan[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, chan) != 0) {
        ::close(ready_pipe[0]);
        ::close(ready_pipe[1]);
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(ready_pipe[0]);
        ::close(ready_pipe[1]);
        ::close(chan[0]);
        ::close(chan[1]);
        return false;
    }
    if (pid == 0) {
        ::close(ready_pipe[0]);
        ::close(chan[0]);
        for (const auto& w : workers_) {
            if (w.master_channel_fd >= 0) {
                ::close(w.master_channel_fd);
            }
        }
        ProxyWorker worker(listen_fd_, chan[1], ready_pipe[1], generation, cfg);
        const int code = worker.run();
        ::_exit(code);
    }

    ::close(ready_pipe[1]);
    ::close(chan[1]);
    setNonBlockMaster(chan[0]);

    pollfd pfd{ready_pipe[0], POLLIN, 0};
    bool ready_ok = false;
    while (true) {
        const int pr = ::poll(&pfd, 1, 3000);
        if (pr < 0 && errno == EINTR) {
            continue;
        }
        if (pr > 0 && (pfd.revents & POLLIN)) {
            char b = 0;
            const ssize_t r = ::read(ready_pipe[0], &b, 1);
            ready_ok = (r == 1 && b == 'R');
        }
        break;
    }
    ::close(ready_pipe[0]);

    ProxyWorkerRecord rec;
    rec.pid = pid;
    rec.generation = generation;
    rec.config_version = cfg.version;
    rec.master_channel_fd = chan[0];
    workers_.push_back(rec);
    return ready_ok;
}

bool ProxyMaster::reload(const std::string& new_config_path)
{
    const ProxyConfigResult loaded = ProxyConfigStore::loadAndValidate(new_config_path);
    if (!loaded.ok) {
        ++reloads_failed_;
        std::cout << "[master] reload rejected (" << loaded.error
                  << "), keeping generation=" << current_generation_
                  << " config=" << active_config_.version << "\n";
        return false;
    }

    const std::uint32_t next_gen = current_generation_ + 1;
    std::cout << "[master] spawning generation=" << next_gen
              << " config=" << loaded.config.version
              << " filter_tag=" << loaded.config.filter_tag << "\n";

    std::size_t spawned = 0;
    for (int i = 0; i < loaded.config.worker_processes; ++i) {
        if (!spawnWorker(loaded.config, next_gen)) {
            for (std::size_t j = 0; j < spawned; ++j) {
                ProxyWorkerRecord& r = workers_[workers_.size() - 1 - j];
                if (r.alive) {
                    ::kill(r.pid, SIGKILL);
                }
            }
            reapExited();
            ++reloads_failed_;
            return false;
        }
        ++spawned;
    }

    active_config_ = loaded.config;
    current_generation_ = next_gen;

    for (auto& rec : workers_) {
        if (rec.alive && rec.generation < current_generation_ && !rec.exiting) {
            rec.exiting = true;
            ProxyControlMsg q{};
            q.cmd = static_cast<std::uint32_t>(ProxyControlCmd::kQuit);
            q.generation = rec.generation;
            q.pid = rec.pid;
            sendMsg(rec.master_channel_fd, q);
            waitForExitAck(rec, 1500);
        }
    }
    return true;
}

bool ProxyMaster::waitForExitAck(ProxyWorkerRecord& rec, int timeout_ms)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd pfd{rec.master_channel_fd, POLLIN, 0};
        const int pr = ::poll(&pfd, 1, 50);
        if (pr < 0 && errno == EINTR) {
            continue;
        }
        if (pr > 0 && (pfd.revents & POLLIN)) {
            ProxyControlMsg ack{};
            if (recvMsg(rec.master_channel_fd, ack) &&
                static_cast<ProxyControlCmd>(ack.cmd) == ProxyControlCmd::kAckExiting) {
                return true;
            }
        }
        int status = 0;
        const pid_t reaped = ::waitpid(rec.pid, &status, WNOHANG);
        if (reaped == rec.pid) {
            handleExitedPid(rec.pid, status);
            return true;
        }
    }
    return false;
}

void ProxyMaster::reapExited()
{
    while (true) {
        int status = 0;
        const pid_t pid = ::waitpid(-1, &status, WNOHANG);
        if (pid > 0) {
            handleExitedPid(pid, status);
        } else if (pid < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

void ProxyMaster::handleExitedPid(pid_t pid, int status)
{
    for (auto& rec : workers_) {
        if (rec.pid == pid && rec.alive) {
            rec.alive = false;
            rec.exit_status = status;
            if (rec.master_channel_fd >= 0) {
                ::close(rec.master_channel_fd);
                rec.master_channel_fd = -1;
            }
            if (rec.exiting) {
                ++drained_workers_;
                std::cout << "[master] reaped drained worker gen=" << rec.generation
                          << " pid=" << rec.pid << "\n";
            } else if (stopping_) {
                std::cout << "[master] reaped stopped worker gen=" << rec.generation
                          << " pid=" << rec.pid << "\n";
            } else {
                std::cout << "[master] worker gen=" << rec.generation
                          << " pid=" << rec.pid << " exited unexpectedly\n";
            }
            break;
        }
    }
}

std::vector<ProxyWorkerRecord> ProxyMaster::aliveWorkers() const
{
    std::vector<ProxyWorkerRecord> out;
    for (const auto& rec : workers_) {
        if (rec.alive) {
            out.push_back(rec);
        }
    }
    return out;
}

void ProxyMaster::stopAll()
{
    stopping_ = true;
    for (auto& rec : workers_) {
        if (rec.alive && rec.master_channel_fd >= 0) {
            ProxyControlMsg t{};
            t.cmd = static_cast<std::uint32_t>(ProxyControlCmd::kTerminate);
            t.generation = rec.generation;
            t.pid = rec.pid;
            sendMsg(rec.master_channel_fd, t);
        }
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
    while (std::chrono::steady_clock::now() < deadline) {
        reapExited();
        if (aliveWorkers().empty()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    for (auto& rec : workers_) {
        if (rec.alive) {
            ::kill(rec.pid, SIGKILL);
        }
    }
    reapExited();
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}
