#include "echo_scenarios.hpp"

#include "channel.hpp"
#include "event_loop.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

using namespace reactor_lab;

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

struct Listener {
    UniqueFd fd;
    std::uint16_t port = 0;
};

Listener create_loopback_listener() {
    int raw = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (raw < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    UniqueFd fd(raw);

    int opt = 1;
    ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error(std::string("bind failed: ") + std::strerror(errno));
    }
    if (::listen(fd.get(), 16) < 0) {
        throw std::runtime_error(std::string("listen failed: ") + std::strerror(errno));
    }

    socklen_t len = sizeof(addr);
    if (::getsockname(fd.get(), reinterpret_cast<sockaddr*>(&addr), &len) < 0) {
        throw std::runtime_error(std::string("getsockname failed: ") + std::strerror(errno));
    }
    return {std::move(fd), ::ntohs(addr.sin_port)};
}

UniqueFd connect_loopback(std::uint16_t port) {
    int raw = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (raw < 0) {
        throw std::runtime_error(std::string("client socket failed: ") + std::strerror(errno));
    }
    UniqueFd fd(raw);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = ::htons(port);
    if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error(std::string("connect failed: ") + std::strerror(errno));
    }
    return fd;
}

UniqueFd accept_nonblock(int listen_fd) {
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    int raw = ::accept4(listen_fd, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (raw < 0) {
        throw std::runtime_error(std::string("accept4 failed: ") + std::strerror(errno));
    }
    return UniqueFd(raw);
}

void send_all(int fd, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
        if (n <= 0) {
            throw std::runtime_error("send failed");
        }
        sent += static_cast<std::size_t>(n);
    }
}

std::string recv_exact(int fd, std::size_t bytes) {
    std::string out(bytes, '\0');
    std::size_t got = 0;
    while (got < bytes) {
        ssize_t n = ::recv(fd, out.data() + got, bytes - got, 0);
        if (n <= 0) {
            throw std::runtime_error("recv failed");
        }
        got += static_cast<std::size_t>(n);
    }
    return out;
}

void echo_read_cb(int fd, Channel* channel, std::string& echoed, bool& saw_eof) {
    char buf[1024];
    while (true) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            echoed.append(buf, static_cast<std::size_t>(n));
            send_all(fd, std::string_view(buf, static_cast<std::size_t>(n)));
        } else if (n == 0) {
            saw_eof = true;
            channel->disableAll();
            channel->remove();
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            throw std::runtime_error(std::string("read failed: ") + std::strerror(errno));
        }
    }
}

bool scenario_idle_vs_active() {
    auto listener = create_loopback_listener();
    EventLoop loop;

    UniqueFd client_idle = connect_loopback(listener.port);
    UniqueFd srv_idle = accept_nonblock(listener.fd.get());
    UniqueFd client_active = connect_loopback(listener.port);
    UniqueFd srv_active = accept_nonblock(listener.fd.get());

    std::string idle_msg;
    std::string active_msg;
    bool idle_eof = false;
    bool active_eof = false;

    Channel ch_idle(&loop, srv_idle.get(), "idle-conn");
    Channel ch_active(&loop, srv_active.get(), "active-conn");
    ch_idle.setReadCallback([&]() { echo_read_cb(srv_idle.get(), &ch_idle, idle_msg, idle_eof); });
    ch_active.setReadCallback([&]() { echo_read_cb(srv_active.get(), &ch_active, active_msg, active_eof); });
    ch_idle.enableReading();
    ch_active.enableReading();

    const int idle_round = loop.runOnce(30);
    std::cout << "round=idle ready=" << idle_round
              << " timeout_polls=" << loop.stats().timeout_polls
              << " idle_handles=" << ch_idle.handle_count()
              << " active_handles=" << ch_active.handle_count()
              << " channels=" << loop.channelCount() << '\n';

    const std::string payload = "hello-reactor\n";
    send_all(client_active.get(), payload);
    const int active_round = loop.runOnce(50);
    const std::string echoed = recv_exact(client_active.get(), payload.size());
    std::cout << "round=active ready=" << active_round
              << " active_revents=" << Channel::eventsToString(ch_active.revents())
              << " idle_handles=" << ch_idle.handle_count()
              << " active_reads=" << ch_active.read_count()
              << " echoed_bytes=" << echoed.size() << '\n';

    client_active.reset();
    const int eof_round = loop.runOnce(50);
    std::cout << "round=eof ready=" << eof_round
              << " active_eof=" << active_eof
              << " active_idx=" << ch_active.index()
              << " idle_handles=" << ch_idle.handle_count()
              << " channels=" << loop.channelCount()
              << " ctl_add=" << loop.stats().ctl_add
              << " ctl_del=" << loop.stats().ctl_del << '\n';

    ch_idle.disableAll();
    ch_idle.remove();

    return idle_round == 0 &&
           loop.stats().timeout_polls == 1 &&
           active_round == 1 &&
           echoed == payload &&
           active_msg == payload &&
           idle_msg.empty() &&
           ch_idle.handle_count() == 0 &&
           ch_idle.read_count() == 0 &&
           ch_active.read_count() == 2 &&
           eof_round == 1 &&
           active_eof &&
           ch_active.index() == Channel::kNew &&
           loop.channelCount() == 0;
}

bool scenario_lt_unread() {
    auto listener = create_loopback_listener();
    EventLoop loop;

    UniqueFd client = connect_loopback(listener.port);
    UniqueFd server = accept_nonblock(listener.fd.get());
    Channel ch(&loop, server.get(), "lt-conn");

    int unread_wakeups = 0;
    std::string echoed;
    bool saw_eof = false;
    ch.setReadCallback([&]() { ++unread_wakeups; });
    ch.enableReading();

    const std::string msg = "ping";
    send_all(client.get(), msg);

    int ready_sum = 0;
    for (int i = 0; i < 3; ++i) {
        ready_sum += loop.runOnce(20);
    }
    std::cout << "phase=unread_lt polls=3 ready_sum=" << ready_sum
              << " unread_wakeups=" << unread_wakeups
              << " idx=" << ch.index() << '\n';

    ch.disableReading();
    const int masked_ready = loop.runOnce(20);
    std::cout << "phase=disable_reading ready=" << masked_ready
              << " idx=" << ch.index()
              << " ctl_del=" << loop.stats().ctl_del << '\n';

    ch.setReadCallback([&]() { echo_read_cb(server.get(), &ch, echoed, saw_eof); });
    ch.enableReading();
    const int drain_ready = loop.runOnce(50);
    const std::string reply = recv_exact(client.get(), msg.size());
    const int after_drain = loop.runOnce(20);
    std::cout << "phase=enable_and_drain drain_ready=" << drain_ready
              << " reply=" << reply
              << " after_drain_ready=" << after_drain
              << " ctl_add=" << loop.stats().ctl_add << '\n';

    const int ctl_del_before_cleanup = loop.stats().ctl_del;
    ch.disableAll();
    ch.remove();

    return ready_sum == 3 &&
           unread_wakeups == 3 &&
           masked_ready == 0 &&
           drain_ready == 1 &&
           reply == msg &&
           echoed == msg &&
           after_drain == 0 &&
           !saw_eof &&
           ctl_del_before_cleanup == 1 &&
           loop.stats().ctl_del == 2 &&
           loop.stats().ctl_add == 2;
}

struct Session {
    Session(EventLoop* loop, UniqueFd fd, std::string name, std::vector<std::string>& log)
        : fd(std::move(fd)),
          channel(loop, this->fd.get(), std::move(name)),
          log(log) {}

    ~Session() {
        log.push_back("session_destroyed");
    }

    UniqueFd fd;
    Channel channel;
    std::vector<std::string>& log;
};

bool scenario_tie_guard_and_eof() {
    auto listener = create_loopback_listener();
    EventLoop loop;
    std::vector<std::string> log;
    std::map<std::string, std::shared_ptr<Session>> sessions;

    UniqueFd client = connect_loopback(listener.port);
    UniqueFd server = accept_nonblock(listener.fd.get());

    auto session = std::make_shared<Session>(&loop, std::move(server), "tied-conn", log);
    Session* session_ptr = session.get();
    std::weak_ptr<Session> weak_session = session;
    sessions["tied-conn"] = session;
    session_ptr->channel.tie(session);

    bool event_handling_inside_close = false;
    bool expired_inside_close = true;
    std::string server_read;

    auto on_close = [&]() {
        event_handling_inside_close = loop.event_handling();
        session_ptr->channel.disableAll();
        session_ptr->channel.remove();
        sessions.erase("tied-conn");
        expired_inside_close = weak_session.expired();
        log.push_back("erased_map_on_close");
    };
    session_ptr->channel.setCloseCallback(on_close);

    session_ptr->channel.setReadCallback([&]() {
        char buf[256];
        while (true) {
            ssize_t n = ::read(session_ptr->fd.get(), buf, sizeof(buf));
            if (n > 0) {
                server_read.append(buf, static_cast<std::size_t>(n));
                send_all(session_ptr->fd.get(), std::string_view(buf, static_cast<std::size_t>(n)));
            } else if (n == 0) {
                log.push_back("eof_in_read_cb");
                on_close();
                break;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                throw std::runtime_error("unexpected read error");
            }
        }
    });

    session_ptr->channel.enableReading();
    session.reset();

    send_all(client.get(), "bye");
    const int data_ready = loop.runOnce(50);
    const std::string reply = recv_exact(client.get(), 3);

    client.reset();
    const int eof_ready = loop.runOnce(50);
    log.push_back("after_run_once");

    // Verify expired tie_ skips handleEventWithGuard on a detached Channel.
    std::shared_ptr<int> ephemeral = std::make_shared<int>(42);
    Channel expired_ch(&loop, -1, "expired-tie");
    expired_ch.tie(ephemeral);
    bool skipped_cb_called = false;
    expired_ch.setReadCallback([&]() { skipped_cb_called = true; });
    ephemeral.reset();
    expired_ch.set_revents(EPOLLIN);
    expired_ch.handleEvent();

    std::cout << "data_ready=" << data_ready
              << " reply=" << reply
              << " eof_ready=" << eof_ready
              << " expired_inside_close=" << expired_inside_close
              << " expired_after_run_once=" << weak_session.expired()
              << " event_handling_inside_close=" << event_handling_inside_close
              << " guarded_skip_count=" << expired_ch.guarded_skip_count()
              << " lifecycle=[";
    for (std::size_t i = 0; i < log.size(); ++i) {
        if (i > 0) {
            std::cout << " -> ";
        }
        std::cout << log[i];
    }
    std::cout << "]\n";

    const std::vector<std::string> expected_log{
        "eof_in_read_cb",
        "erased_map_on_close",
        "session_destroyed",
        "after_run_once",
    };
    return data_ready == 1 &&
           reply == "bye" &&
           server_read == "bye" &&
           eof_ready == 1 &&
           event_handling_inside_close &&
           !expired_inside_close &&
           weak_session.expired() &&
           expired_ch.guarded_skip_count() == 1 &&
           !skipped_cb_called &&
           log == expected_log;
}

} // namespace

bool run_reactor_scenario(std::string_view name) {
    if (name == "idle-active") {
        return scenario_idle_vs_active();
    }
    if (name == "lt-unread") {
        return scenario_lt_unread();
    }
    if (name == "tie-eof") {
        return scenario_tie_guard_and_eof();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
