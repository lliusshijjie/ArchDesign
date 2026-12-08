#include "backpressure_scenarios.hpp"

#include "buffered_connection.hpp"
#include "event_loop.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {

using namespace backpressure_lab;
using namespace reactor_lab;

constexpr std::size_t kChunkBytes = 64 * 1024;
constexpr std::size_t kChunkCount = 16;
constexpr std::size_t kPayloadBytes = kChunkBytes * kChunkCount; // 1 MiB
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
    int release() {
        int tmp = fd_;
        fd_ = -1;
        return tmp;
    }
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

Listener create_listener() {
    int raw = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (raw < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    UniqueFd fd(raw);

    int opt = 1;
    ::setsockopt(fd.get(), SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    ::setsockopt(fd.get(), SOL_SOCKET, SO_SNDBUF, &kSockBufBytes, sizeof(kSockBufBytes));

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
    ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &kSockBufBytes, sizeof(kSockBufBytes));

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
    ::setsockopt(raw, SOL_SOCKET, SO_SNDBUF, &kSockBufBytes, sizeof(kSockBufBytes));
    return UniqueFd(raw);
}

std::string make_payload(std::size_t bytes) {
    std::string out(bytes, '\0');
    for (std::size_t i = 0; i < bytes; ++i) {
        out[i] = static_cast<char>('A' + (i % 26));
    }
    return out;
}

std::size_t drain_client_up_to(int fd, std::string& out, std::size_t limit) {
    char buf[16 * 1024];
    std::size_t total = 0;
    while (total < limit) {
        const std::size_t want = std::min(sizeof(buf), limit - total);
        const ssize_t n = ::recv(fd, buf, want, MSG_DONTWAIT);
        if (n > 0) {
            out.append(buf, static_cast<std::size_t>(n));
            total += static_cast<std::size_t>(n);
        } else if (n == 0) {
            break;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            throw std::runtime_error(std::string("recv failed: ") + std::strerror(errno));
        }
    }
    return total;
}

bool scenario_normal_vs_slow() {
    const std::string payload = make_payload(kPayloadBytes);
    constexpr std::size_t kHighWater = 128 * 1024;
    auto listener = create_listener();

    // 1) Normal reader: drains continuously on a reader thread.
    EventLoop normal_loop;
    UniqueFd normal_client = connect_loopback(listener.port);
    UniqueFd normal_srv = accept_nonblock(listener.fd.get());
    BufferedConnection normal_conn(&normal_loop, normal_srv.release(), "normal-conn", kHighWater);
    normal_conn.setHighWaterMarkCallback([](std::size_t) {});
    normal_conn.setWriteCompleteCallback([]() {});

    std::string normal_received;
    normal_received.reserve(kPayloadBytes);
    std::thread reader_thread([&]() {
        char buf[16 * 1024];
        while (normal_received.size() < kPayloadBytes) {
            const ssize_t n = ::recv(normal_client.get(), buf, sizeof(buf), 0);
            if (n > 0) {
                normal_received.append(buf, static_cast<std::size_t>(n));
            } else if (n == 0) {
                break;
            } else if (errno != EINTR) {
                break;
            }
        }
    });

    for (std::size_t i = 0; i < kChunkCount; ++i) {
        normal_conn.send(std::string_view(payload.data() + i * kChunkBytes, kChunkBytes));
        while (normal_conn.isWriting() || normal_conn.outputBytes() > 0) {
            normal_loop.runOnce(5);
        }
    }
    reader_thread.join();
    const int normal_idle = normal_loop.runOnce(20);
    const auto normal_m = normal_conn.metrics();
    std::cout << "mode=normal sent=" << normal_m.total_bytes_sent
              << " peak_buf=" << normal_m.peak_output_bytes
              << " short_writes=" << normal_m.short_writes
              << " ewouldblock=" << normal_m.ewouldblock_count
              << " handle_write=" << normal_m.handle_write_calls
              << " hwm_calls=" << normal_m.high_water_calls
              << " write_complete=" << normal_m.write_complete_calls
              << " idle_after=" << normal_idle << '\n';

    // 2) Slow reader: pauses completely during burst, then drains 16 KiB per step.
    EventLoop slow_loop;
    UniqueFd slow_client = connect_loopback(listener.port);
    UniqueFd slow_srv = accept_nonblock(listener.fd.get());
    BufferedConnection slow_conn(&slow_loop, slow_srv.release(), "slow-conn", kHighWater);
    slow_conn.setHighWaterMarkCallback([](std::size_t) {});
    slow_conn.setWriteCompleteCallback([]() {});

    for (std::size_t i = 0; i < kChunkCount; ++i) {
        slow_conn.send(std::string_view(payload.data() + i * kChunkBytes, kChunkBytes));
    }
    const std::size_t backlog_after_burst = slow_conn.outputBytes();
    const bool writing_during_backlog = slow_conn.isWriting();

    std::string slow_received;
    slow_received.reserve(kPayloadBytes);
    for (int rounds = 0; rounds < 512 && slow_received.size() < kPayloadBytes; ++rounds) {
        drain_client_up_to(slow_client.get(), slow_received, 16 * 1024);
        slow_loop.runOnce(50);
    }
    while (slow_received.size() < kPayloadBytes) {
        if (drain_client_up_to(slow_client.get(), slow_received, 16 * 1024) == 0) {
            break;
        }
    }
    const int slow_idle = slow_loop.runOnce(20);
    const auto slow_m = slow_conn.metrics();
    std::cout << "mode=slow sent=" << slow_m.total_bytes_sent
              << " burst_backlog=" << backlog_after_burst
              << " peak_buf=" << slow_m.peak_output_bytes
              << " short_writes=" << slow_m.short_writes
              << " ewouldblock=" << slow_m.ewouldblock_count
              << " handle_write=" << slow_m.handle_write_calls
              << " hwm_calls=" << slow_m.high_water_calls
              << " write_complete=" << slow_m.write_complete_calls
              << " idle_after=" << slow_idle << '\n';

    return normal_received == payload &&
           !normal_conn.isWriting() &&
           normal_conn.outputBytes() == 0 &&
           normal_m.high_water_calls == 0 &&
           normal_m.peak_output_bytes < kHighWater &&
           normal_m.write_complete_calls >= 1 &&
           normal_idle == 0 &&
           slow_received == payload &&
           writing_during_backlog &&
           backlog_after_burst >= kHighWater &&
           slow_m.high_water_calls == 1 &&
           slow_m.peak_output_bytes >= kHighWater &&
           slow_m.peak_output_bytes > normal_m.peak_output_bytes &&
           (slow_m.short_writes + slow_m.ewouldblock_count) >= 1 &&
           slow_m.handle_write_calls >= 2 &&
           slow_m.write_complete_calls >= 1 &&
           !slow_conn.isWriting() &&
           slow_conn.outputBytes() == 0 &&
           slow_idle == 0;
}

bool scenario_backpressure_cap() {
    const std::string payload = make_payload(kPayloadBytes);
    auto listener = create_listener();

    // A) High-water pause + writeComplete resume bounds peak output buffer.
    constexpr std::size_t kHighWater = 128 * 1024;
    EventLoop loop_a;
    UniqueFd client_a = connect_loopback(listener.port);
    UniqueFd srv_a = accept_nonblock(listener.fd.get());
    BufferedConnection conn_a(&loop_a, srv_a.release(), "bp-pause", kHighWater);

    bool paused = false;
    std::size_t pause_count = 0;
    std::size_t resume_count = 0;
    conn_a.setHighWaterMarkCallback([&](std::size_t queued) {
        (void)queued;
        paused = true;
        ++pause_count;
    });
    conn_a.setWriteCompleteCallback([&]() {
        if (paused) {
            paused = false;
            ++resume_count;
        }
    });

    std::size_t next_chunk = 0;
    std::string recv_a;
    recv_a.reserve(kPayloadBytes);
    for (int step = 0; step < 512 && (next_chunk < kChunkCount || recv_a.size() < kPayloadBytes); ++step) {
        while (!paused && next_chunk < kChunkCount) {
            conn_a.send(std::string_view(payload.data() + next_chunk * kChunkBytes, kChunkBytes));
            ++next_chunk;
        }
        drain_client_up_to(client_a.get(), recv_a, 32 * 1024);
        loop_a.runOnce(50);
    }
    const auto ma = conn_a.metrics();
    std::cout << "subcase=pause_resume sent=" << ma.total_bytes_sent
              << " peak_buf=" << ma.peak_output_bytes
              << " pause_count=" << pause_count
              << " resume_count=" << resume_count
              << " hwm_calls=" << ma.high_water_calls
              << " write_complete=" << ma.write_complete_calls << '\n';

    // B) Hard cap closes unresponsive connection instead of growing unboundedly.
    constexpr std::size_t kHardCap = 256 * 1024;
    EventLoop loop_b;
    UniqueFd client_b = connect_loopback(listener.port);
    UniqueFd srv_b = accept_nonblock(listener.fd.get());
    BufferedConnection conn_b(&loop_b, srv_b.release(), "bp-hardcap", 64 * 1024);

    bool closed_on_hard_cap = false;
    for (std::size_t i = 0; i < kChunkCount && conn_b.connected(); ++i) {
        conn_b.send(std::string_view(payload.data() + i * kChunkBytes, kChunkBytes));
        if (conn_b.outputBytes() >= kHardCap) {
            closed_on_hard_cap = true;
            conn_b.forceClose();
        }
    }
    const auto mb = conn_b.metrics();
    std::cout << "subcase=hard_cap closed_on_cap=" << closed_on_hard_cap
              << " connected=" << conn_b.connected()
              << " is_writing=" << conn_b.isWriting()
              << " peak_buf=" << mb.peak_output_bytes
              << " channels=" << loop_b.channelCount() << '\n';

    return recv_a == payload &&
           pause_count >= 1 &&
           resume_count >= 1 &&
           ma.peak_output_bytes <= kHighWater + kChunkBytes &&
           !conn_a.isWriting() &&
           closed_on_hard_cap &&
           !conn_b.connected() &&
           !conn_b.isWriting() &&
           loop_b.channelCount() == 0 &&
           mb.peak_output_bytes <= kHardCap + kChunkBytes;
}

bool scenario_order_and_epipe() {
    auto listener = create_listener();

    // A) Direct write must be skipped while outputBuffer_ is non-empty to preserve FIFO order.
    EventLoop loop_a;
    UniqueFd client_a = connect_loopback(listener.port);
    UniqueFd srv_a = accept_nonblock(listener.fd.get());
    BufferedConnection conn_a(&loop_a, srv_a.release(), "order-conn", 64 * 1024);

    const std::string body(512 * 1024, 'A');
    const std::string marker = "TAIL-MARKER-1234";
    conn_a.send(body);
    const bool queued_before_marker = conn_a.isWriting() && conn_a.outputBytes() > 0;

    std::string received;
    received.reserve(body.size() + marker.size());
    // Client reads 32 KiB so the socket has free send space again, while outputBuffer_ still has data.
    drain_client_up_to(client_a.get(), received, 32 * 1024);
    conn_a.send(marker);
    const std::size_t skipped = conn_a.metrics().direct_write_skipped_while_queued;

    for (int step = 0; step < 512 && received.size() < body.size() + marker.size(); ++step) {
        drain_client_up_to(client_a.get(), received, 32 * 1024);
        loop_a.runOnce(50);
    }
    while (received.size() < body.size() + marker.size()) {
        if (drain_client_up_to(client_a.get(), received, 32 * 1024) == 0) {
            break;
        }
    }

    const bool order_ok = received.size() == body.size() + marker.size() &&
                          received.compare(0, body.size(), body) == 0 &&
                          received.compare(body.size(), marker.size(), marker) == 0;
    std::cout << "subcase=fifo_order queued=" << queued_before_marker
              << " skipped_direct=" << skipped
              << " total_recv=" << received.size()
              << " order_ok=" << order_ok << '\n';

    // B) Writing to a reset peer sets faultError and does not buffer unsent bytes.
    EventLoop loop_b;
    UniqueFd client_b = connect_loopback(listener.port);
    UniqueFd srv_b = accept_nonblock(listener.fd.get());
    const int srv_fd = srv_b.get();
    BufferedConnection conn_b(&loop_b, srv_b.release(), "rst-conn", 64 * 1024);

    linger lg{1, 0};
    ::setsockopt(client_b.get(), SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
    client_b.reset();

    pollfd pfd{srv_fd, POLLERR | POLLHUP | POLLRDHUP, 0};
    ::poll(&pfd, 1, 50);

    const std::string probe(kChunkBytes, 'Z');
    conn_b.send(probe);
    const auto mb = conn_b.metrics();
    std::cout << "subcase=rst_fault revents=" << pfd.revents
              << " fault_errors=" << mb.fault_errors
              << " output_bytes=" << conn_b.outputBytes()
              << " is_writing=" << conn_b.isWriting() << '\n';

    return queued_before_marker &&
           skipped == 1 &&
           order_ok &&
           mb.fault_errors >= 1 &&
           conn_b.outputBytes() == 0 &&
           !conn_b.isWriting();
}

} // namespace

bool run_backpressure_scenario(std::string_view name) {
    ::signal(SIGPIPE, SIG_IGN);
    if (name == "normal-vs-slow") {
        return scenario_normal_vs_slow();
    }
    if (name == "backpressure-cap") {
        return scenario_backpressure_cap();
    }
    if (name == "order-and-epipe") {
        return scenario_order_and_epipe();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
