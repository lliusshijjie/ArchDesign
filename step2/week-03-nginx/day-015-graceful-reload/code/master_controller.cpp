#include "master_controller.hpp"
#include "control_channel.hpp"
#include "worker_process.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

MasterController::~MasterController()
{
    stopAll();
}

bool MasterController::createListeningSocket()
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

bool MasterController::start(const std::string& config_path)
{
    const ConfigLoadResult loaded = ConfigStore::loadAndValidate(config_path);
    if (!loaded.ok) {
        std::cerr << "[master] initial config failed: " << loaded.error << "\n";
        return false;
    }
    if (!createListeningSocket()) {
        std::cerr << "[master] failed to bind shared listening socket\n";
        return false;
    }

    active_config_ = loaded.config;
    current_generation_ = 1;
    std::cout << "[master] bound 127.0.0.1:" << port_
              << " config=" << active_config_.version << "\n" << std::flush;

    for (int i = 0; i < active_config_.worker_processes; ++i) {
        if (!spawnWorker(active_config_, current_generation_)) {
            stopAll();
            return false;
        }
    }
    return true;
}

bool MasterController::spawnWorker(const WorkerConfig& cfg, std::uint32_t generation)
{
    int ready_pipe[2] = {-1, -1};
    if (::pipe2(ready_pipe, O_CLOEXEC) != 0) {
        return false;
    }

    int channel[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, channel) != 0) {
        ::close(ready_pipe[0]);
        ::close(ready_pipe[1]);
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(ready_pipe[0]);
        ::close(ready_pipe[1]);
        ::close(channel[0]);
        ::close(channel[1]);
        return false;
    }

    if (pid == 0) {
        ::close(ready_pipe[0]);
        ::close(channel[0]);
        for (const auto& existing : workers_) {
            if (existing.master_channel_fd >= 0) {
                ::close(existing.master_channel_fd);
            }
        }
        WorkerProcess worker(listen_fd_, channel[1], ready_pipe[1], generation, cfg);
        const int code = worker.run();
        ::_exit(code);
    }

    ::close(ready_pipe[1]);
    ::close(channel[1]);
    setNonBlocking(channel[0]);

    pollfd pfd{};
    pfd.fd = ready_pipe[0];
    pfd.events = POLLIN;
    bool worker_ready = false;
    while (true) {
        const int pr = ::poll(&pfd, 1, 3000);
        if (pr < 0 && errno == EINTR) {
            continue;
        }
        if (pr > 0 && (pfd.revents & POLLIN)) {
            char byte = 0;
            const ssize_t r = ::read(ready_pipe[0], &byte, 1);
            worker_ready = (r == 1 && byte == 'R');
        }
        break;
    }
    ::close(ready_pipe[0]);

    WorkerRecord rec;
    rec.pid = pid;
    rec.generation = generation;
    rec.config_version = cfg.version;
    rec.master_channel_fd = channel[0];
    rec.exiting = false;
    rec.alive = true;
    workers_.push_back(rec);

    if (!worker_ready) {
        std::cerr << "[master] worker pid=" << pid << " failed readiness check\n";
        return false;
    }
    return true;
}

bool MasterController::reload(const std::string& new_config_path)
{
    const ConfigLoadResult loaded = ConfigStore::loadAndValidate(new_config_path);
    if (!loaded.ok) {
        ++reloads_failed_;
        std::cout << "[master] reload rejected (" << loaded.error
                  << "), keeping generation=" << current_generation_
                  << " config=" << active_config_.version << "\n"
                  << std::flush;
        return false;
    }

    const std::uint32_t next_gen = current_generation_ + 1;
    std::cout << "[master] spawning generation=" << next_gen
              << " config=" << loaded.config.version << "\n" << std::flush;

    std::size_t spawned_count = 0;
    for (int i = 0; i < loaded.config.worker_processes; ++i) {
        if (!spawnWorker(loaded.config, next_gen)) {
            for (std::size_t j = 0; j < spawned_count; ++j) {
                WorkerRecord& failed_rec = workers_[workers_.size() - 1 - j];
                if (failed_rec.alive) {
                    ::kill(failed_rec.pid, SIGKILL);
                }
            }
            reapAndSupervise(false);
            ++reloads_failed_;
            return false;
        }
        ++spawned_count;
    }

    active_config_ = loaded.config;
    current_generation_ = next_gen;

    for (auto& rec : workers_) {
        if (rec.alive && rec.generation < current_generation_ && !rec.exiting) {
            rec.exiting = true;
            ControlMsg quit_msg{};
            quit_msg.cmd = static_cast<std::uint32_t>(ControlCmd::kQuit);
            quit_msg.generation = rec.generation;
            quit_msg.pid = rec.pid;
            sendControlMsg(rec.master_channel_fd, quit_msg);
            waitForExitAck(rec, 1500);
        }
    }

    ++reloads_succeeded_;
    return true;
}

bool MasterController::waitForExitAck(WorkerRecord& rec, int timeout_ms)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        pollfd pfd{};
        pfd.fd = rec.master_channel_fd;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, 50);
        if (pr < 0 && errno == EINTR) {
            continue;
        }
        if (pr > 0 && (pfd.revents & POLLIN)) {
            ControlMsg ack{};
            if (recvControlMsg(rec.master_channel_fd, ack) &&
                static_cast<ControlCmd>(ack.cmd) == ControlCmd::kAckExiting) {
                return true;
            }
        }
        int status = 0;
        const pid_t reaped = ::waitpid(rec.pid, &status, WNOHANG);
        if (reaped == rec.pid) {
            handleExitedPid(rec.pid, status, false);
            return true;
        }
    }
    return false;
}

void MasterController::reapAndSupervise(bool respawn_active_crashes)
{
    while (true) {
        int status = 0;
        const pid_t pid = ::waitpid(-1, &status, WNOHANG);
        if (pid > 0) {
            handleExitedPid(pid, status, respawn_active_crashes);
        } else if (pid < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
}

void MasterController::handleExitedPid(pid_t pid, int status, bool respawn_active_crashes)
{
    bool need_respawn = false;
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
                          << " pid=" << rec.pid << "\n" << std::flush;
            } else if (stopping_) {
                std::cout << "[master] reaped stopped worker gen=" << rec.generation
                          << " pid=" << rec.pid << "\n" << std::flush;
            } else {
                std::cout << "[master] active worker gen=" << rec.generation
                          << " pid=" << rec.pid << " exited unexpectedly\n" << std::flush;
                if (respawn_active_crashes && rec.generation == current_generation_) {
                    need_respawn = true;
                }
            }
            break;
        }
    }

    if (need_respawn) {
        ++respawn_count_;
        std::cout << "[master] respawning replacement worker on generation="
                  << current_generation_ << "\n" << std::flush;
        spawnWorker(active_config_, current_generation_);
    }
}

std::vector<WorkerRecord> MasterController::aliveWorkers() const
{
    std::vector<WorkerRecord> out;
    for (const auto& rec : workers_) {
        if (rec.alive) {
            out.push_back(rec);
        }
    }
    return out;
}

void MasterController::stopAll()
{
    stopping_ = true;
    for (auto& rec : workers_) {
        if (rec.alive && rec.master_channel_fd >= 0) {
            ControlMsg term{};
            term.cmd = static_cast<std::uint32_t>(ControlCmd::kTerminate);
            term.generation = rec.generation;
            term.pid = rec.pid;
            sendControlMsg(rec.master_channel_fd, term);
        }
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
    while (std::chrono::steady_clock::now() < deadline) {
        reapAndSupervise(false);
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
    reapAndSupervise(false);

    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}
