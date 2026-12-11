#include "lifecycle_scenarios.hpp"

#include "io_loop.hpp"
#include "lifecycle_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

using namespace lifecycle_lab;

constexpr int kSockBufBytes = 16 * 1024;

class UniqueFd {
public:
    UniqueFd() = default;
    explicit UniqueFd(int fd) : fd_(fd) {}
    ~UniqueFd() { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

    int get() const { return fd_; }
    void reset(int fd = -1) {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = fd;
    }

private:
    int fd_ = -1;
};

int pickFreePort() {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    socklen_t len = sizeof(addr);
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    const int port = ::ntohs(addr.sin_port);
    ::close(fd);
    return port;
}

UniqueFd connectLoopback(int port, int rcvbuf_bytes) {
    int raw = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (raw < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    UniqueFd fd(raw);
    if (rcvbuf_bytes > 0) {
        ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &rcvbuf_bytes, sizeof(rcvbuf_bytes));
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = ::htons(static_cast<uint16_t>(port));
    if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error(std::string("connect failed: ") + std::strerror(errno));
    }
    return fd;
}

void sendAll(int fd, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
        if (n <= 0) {
            throw std::runtime_error("send failed");
        }
        sent += static_cast<std::size_t>(n);
    }
}

void printTrace(std::string_view label, const LifecycleLog& log) {
    const auto steps = log.snapshot();
    std::cout << label << " steps=[";
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (i > 0) {
            std::cout << " -> ";
        }
        std::cout << steps[i].event << '(' << toString(steps[i].state)
                  << ",out=" << steps[i].output_bytes << ')';
    }
    std::cout << "]\n";
}

bool scenario_shutdown_drain() {
    const int port = pickFreePort();
    muduo_mini::IoLoop base;
    LifecycleLog log;
    LifecycleConnPtr server_conn;
    std::mutex mu;
    std::condition_variable cv;
    std::string half_open_msg;
    ConnState state_on_half_open_msg = ConnState::kConnecting;

    bool ok = false;
    {
        LifecycleServer server(&base, port, kSockBufBytes, &log);
        server.setThreadNum(1);
        server.setConnectionCallback([&](const LifecycleConnPtr& c) {
            if (c->connected()) {
                std::lock_guard<std::mutex> lock(mu);
                server_conn = c;
                cv.notify_all();
            }
        });
        server.setMessageCallback([&](const LifecycleConnPtr& c, std::string& data) {
            std::lock_guard<std::mutex> lock(mu);
            half_open_msg.append(data);
            state_on_half_open_msg = c->state();
            cv.notify_all();
        });
        server.start();

        std::thread driver([&]() {
            UniqueFd client = connectLoopback(port, kSockBufBytes);
            LifecycleConnPtr conn;
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [&]() { return server_conn != nullptr; });
                conn = server_conn;
                server_conn.reset();
            }

            const std::string payload(512 * 1024, 'A');
            conn->send(payload);
            conn->shutdown();
            const bool rejected_accepted = conn->send("REJECTED");

            log.waitFor("shutdown_in_loop", 2000);
            sendAll(client.get(), "from-peer-half-open");
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait_for(lock, std::chrono::seconds(2), [&]() {
                    return half_open_msg == "from-peer-half-open";
                });
            }

            std::string received;
            received.reserve(payload.size());
            char buf[8192];
            while (true) {
                const ssize_t n = ::recv(client.get(), buf, sizeof(buf), 0);
                if (n > 0) {
                    received.append(buf, static_cast<std::size_t>(n));
                } else {
                    break;
                }
            }
            const bool saw_eof = (received == payload);
            conn.reset();
            client.reset();
            log.waitFor("conn_dtor", 2000);

            const int idx_sh = log.indexOf("shutdown_in_loop");
            const int idx_drain = log.indexOf("shutdown_write_after_drain");
            const int idx_eof = log.indexOf("peer_eof");
            const int idx_dtor = log.indexOf("conn_dtor");
            const auto steps = log.snapshot();
            const std::size_t queued_at_sh =
                idx_sh >= 0 ? steps[static_cast<std::size_t>(idx_sh)].output_bytes : 0;

            ok = !rejected_accepted &&
                 queued_at_sh > 0 &&
                 half_open_msg == "from-peer-half-open" &&
                 state_on_half_open_msg == ConnState::kDisconnecting &&
                 saw_eof &&
                 idx_sh >= 0 &&
                 idx_drain > idx_sh &&
                 idx_eof > idx_drain &&
                 idx_dtor > idx_eof;

            std::cout << "queued_at_shutdown=" << queued_at_sh
                      << " rejected_accepted=" << rejected_accepted
                      << " half_open_msg=" << half_open_msg
                      << " state_on_msg=" << toString(state_on_half_open_msg)
                      << " drained_bytes=" << received.size()
                      << " saw_eof=" << saw_eof << '\n';
            printTrace("shutdown_drain", log);
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

bool scenario_eof_order() {
    const int port = pickFreePort();
    muduo_mini::IoLoop base;
    const long base_tid = base.tid();
    LifecycleLog log;
    long io_tid = 0;

    bool ok = false;
    {
        LifecycleServer server(&base, port, 0, &log);
        server.setThreadNum(1);
        server.setConnectionCallback([&](const LifecycleConnPtr& c) {
            if (c->connected()) {
                io_tid = muduo_mini::currentLinuxTid();
            }
        });
        server.setMessageCallback([&](const LifecycleConnPtr& c, std::string& data) {
            c->send(data);
        });
        server.start();

        std::thread driver([&]() {
            {
                UniqueFd client = connectLoopback(port, 0);
                log.waitFor("established", 2000);
                sendAll(client.get(), "hi");
                char buf[16];
                const ssize_t n = ::recv(client.get(), buf, sizeof(buf), 0);
                if (n != 2 || std::string_view(buf, 2) != "hi") {
                    base.quit();
                    return;
                }
            }
            log.waitFor("conn_dtor", 2000);

            const int i_eof = log.indexOf("peer_eof");
            const int i_close = log.indexOf("handle_close_disabled");
            const int i_erase = log.indexOf("map_erased");
            const int i_rem = log.indexOf("connect_destroyed_removed");
            const int i_dtor = log.indexOf("conn_dtor");
            const auto steps = log.snapshot();

            const bool order_ok = i_eof >= 0 && i_eof < i_close && i_close < i_erase &&
                                  i_erase < i_rem && i_rem < i_dtor;
            const bool tid_ok = order_ok &&
                                io_tid != base_tid &&
                                steps[static_cast<std::size_t>(i_eof)].tid == io_tid &&
                                steps[static_cast<std::size_t>(i_erase)].tid == base_tid &&
                                steps[static_cast<std::size_t>(i_rem)].tid == io_tid &&
                                steps[static_cast<std::size_t>(i_dtor)].tid == io_tid;

            ok = order_ok && tid_ok && server.connectionMapSize() == 0;
            std::cout << "base_tid=" << base_tid
                      << " io_tid=" << io_tid
                      << " map_erase_tid=" << (i_erase >= 0 ? steps[static_cast<std::size_t>(i_erase)].tid : 0)
                      << " remove_tid=" << (i_rem >= 0 ? steps[static_cast<std::size_t>(i_rem)].tid : 0)
                      << " dtor_tid=" << (i_dtor >= 0 ? steps[static_cast<std::size_t>(i_dtor)].tid : 0)
                      << " map_size=" << server.connectionMapSize() << '\n';
            printTrace("eof_order", log);
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

bool scenario_pending_task() {
    const int port = pickFreePort();
    muduo_mini::IoLoop base;
    LifecycleLog log;
    std::mutex mu;
    std::condition_variable cv;
    LifecycleConnPtr held_conn;

    bool ok = false;
    {
        LifecycleServer server(&base, port, 0, &log);
        server.setThreadNum(1);
        server.setConnectionCallback([&](const LifecycleConnPtr& c) {
            if (c->connected()) {
                std::lock_guard<std::mutex> lock(mu);
                held_conn = c;
                cv.notify_all();
            }
        });
        server.start();

        std::thread driver([&]() {
            std::weak_ptr<LifecycleConn> weak_conn;
            {
                UniqueFd client = connectLoopback(port, 0);
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [&]() { return held_conn != nullptr; });
                weak_conn = held_conn;
            }

            log.waitFor("connect_destroyed_removed", 2000);
            const bool alive_after_remove = !weak_conn.expired();
            const int dtor_before_late_task = log.indexOf("conn_dtor");

            bool late_send_accepted = true;
            ConnState late_state = ConnState::kConnecting;
            bool late_ran = false;
            {
                LifecycleConnPtr moved = std::move(held_conn);
                muduo_mini::IoLoop* target = moved->ioLoop();
                target->queueInLoop([&, c = std::move(moved)]() {
                    late_state = c->state();
                    late_send_accepted = c->send("late-write");
                    log.record("late_task_ran", c->state(), c->outputBytes());
                    std::lock_guard<std::mutex> lock(mu);
                    late_ran = true;
                    cv.notify_all();
                });
            }
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [&]() { return late_ran; });
            }
            log.waitFor("conn_dtor", 2000);

            const int i_rem = log.indexOf("connect_destroyed_removed");
            const int i_late = log.indexOf("late_task_ran");
            const int i_dtor = log.indexOf("conn_dtor");

            ok = alive_after_remove &&
                 dtor_before_late_task == -1 &&
                 late_state == ConnState::kDisconnected &&
                 !late_send_accepted &&
                 weak_conn.expired() &&
                 i_rem >= 0 && i_rem < i_late && i_late < i_dtor;

            std::cout << "alive_after_remove=" << alive_after_remove
                      << " late_state=" << toString(late_state)
                      << " late_send_accepted=" << late_send_accepted
                      << " expired_after_late_task=" << weak_conn.expired() << '\n';
            printTrace("pending_task", log);
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

} // namespace

bool run_lifecycle_scenario(std::string_view name) {
    ::signal(SIGPIPE, SIG_IGN);
    if (name == "shutdown-drain") {
        return scenario_shutdown_drain();
    }
    if (name == "eof-order") {
        return scenario_eof_order();
    }
    if (name == "pending-task") {
        return scenario_pending_task();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
