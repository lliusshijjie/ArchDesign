#include "review_scenarios.hpp"

#include "framed_echo_server.hpp"
#include "io_loop.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

using namespace framed_echo;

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

UniqueFd connectLoopback(int port, int rcvbuf_bytes) {
    int raw = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (raw < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    UniqueFd fd(raw);
    if (rcvbuf_bytes > 0) {
        ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &rcvbuf_bytes, sizeof(rcvbuf_bytes));
    }
    timeval tv{3, 0};
    ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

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

std::string recvExact(int fd, std::size_t bytes) {
    std::string out(bytes, '\0');
    std::size_t got = 0;
    while (got < bytes) {
        const ssize_t n = ::recv(fd, out.data() + got, bytes - got, 0);
        if (n <= 0) {
            throw std::runtime_error("recvExact failed");
        }
        got += static_cast<std::size_t>(n);
    }
    return out;
}

std::string makeFrame(std::string_view payload) {
    std::string out(4 + payload.size(), '\0');
    const uint32_t be_len = ::htonl(static_cast<uint32_t>(payload.size()));
    std::memcpy(out.data(), &be_len, 4);
    if (!payload.empty()) {
        std::memcpy(out.data() + 4, payload.data(), payload.size());
    }
    return out;
}

std::string recvFrame(int fd) {
    const std::string hdr = recvExact(fd, 4);
    uint32_t be_len = 0;
    std::memcpy(&be_len, hdr.data(), 4);
    const std::size_t len = ::ntohl(be_len);
    return recvExact(fd, len);
}

void printSnapshots(std::string_view label, const std::vector<ConnSnapshot>& snaps) {
    for (const auto& s : snaps) {
        std::cout << label << " conn=" << s.name
                  << " accept_tid=" << s.accept_tid
                  << " io_tid=" << s.io_tid
                  << " frames=" << s.frames_echoed
                  << " peak_out=" << s.peak_output_bytes
                  << " hwm_hits=" << s.high_water_hits
                  << " pending_at_close=" << s.pending_bytes_at_close
                  << " cap=" << s.closed_by_cap
                  << " map_erased=" << s.map_erased
                  << " ch_removed=" << s.channel_removed
                  << " destroyed=" << s.destroyed << '\n';
    }
}

bool scenario_framing() {
    muduo_mini::IoLoop base;
    ServerConfig cfg{2, 64 * 1024, 256 * 1024, 0};
    bool ok = false;

    {
        FramedEchoServer server(&base, 0, cfg);
        server.start();

        std::thread driver([&]() {
            UniqueFd c1 = connectLoopback(server.port(), 0);
            UniqueFd c2 = connectLoopback(server.port(), 0);
            server.waitConnCount(2, 2000);

            // Split header (2 + 2 bytes) and split payload ("hel" + "lo").
            const std::string f1 = makeFrame("hello");
            sendAll(c1.get(), f1.substr(0, 2));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            sendAll(c1.get(), f1.substr(2, 5));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            sendAll(c1.get(), f1.substr(7));
            const std::string r1 = recvFrame(c1.get());

            // Coalesced 2 frames + partial 3rd frame, then remaining bytes.
            const std::string fa = makeFrame("alpha");
            const std::string fb = makeFrame("beta");
            const std::string fg = makeFrame("gamma");
            sendAll(c1.get(), fa + fb + fg.substr(0, 6));
            const std::string ra = recvFrame(c1.get());
            const std::string rb = recvFrame(c1.get());
            sendAll(c1.get(), fg.substr(6));
            const std::string rg = recvFrame(c1.get());

            sendAll(c2.get(), makeFrame("peer-2-ok"));
            const std::string r2 = recvFrame(c2.get());

            c1.reset();
            c2.reset();
            server.waitConnDestroyed("echo#1", 2000);
            server.waitConnDestroyed("echo#2", 2000);

            const auto snaps = server.snapshots();
            printSnapshots("framing", snaps);
            ok = snaps.size() == 2 &&
                 r1 == "hello" && ra == "alpha" && rb == "beta" && rg == "gamma" &&
                 r2 == "peer-2-ok" &&
                 snaps[0].accept_tid == server.baseTid() &&
                 snaps[1].accept_tid == server.baseTid() &&
                 snaps[0].io_tid != snaps[1].io_tid &&
                 snaps[0].frames_echoed == 4 &&
                 snaps[1].frames_echoed == 1 &&
                 snaps[0].destroyed && snaps[1].destroyed;
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

bool scenario_slow_isolation() {
    muduo_mini::IoLoop base;
    ServerConfig cfg{2, 64 * 1024, 256 * 1024, 16 * 1024};
    bool ok = false;

    {
        FramedEchoServer server(&base, 0, cfg);
        server.start();

        std::thread driver([&]() {
            UniqueFd slow = connectLoopback(server.port(), 16 * 1024);
            UniqueFd healthy = connectLoopback(server.port(), 16 * 1024);
            server.waitConnCount(2, 2000);

            // Slow client blasts 12 x 32 KiB frames without ever calling recv().
            const std::string big_frame = makeFrame(std::string(32 * 1024, 'S'));
            for (int i = 0; i < 12; ++i) {
                sendAll(slow.get(), big_frame);
            }
            const bool slow_evicted = server.waitConnDestroyed("echo#1", 3000);

            // Healthy client on IO2 continues normal framed echoes with low latency.
            bool healthy_ok = true;
            std::int64_t max_ms = 0;
            for (int i = 0; i < 5; ++i) {
                const std::string msg = "health-" + std::to_string(i);
                const auto t0 = std::chrono::steady_clock::now();
                sendAll(healthy.get(), makeFrame(msg));
                const std::string got = recvFrame(healthy.get());
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - t0)
                                    .count();
                if (ms > max_ms) {
                    max_ms = ms;
                }
                if (got != msg) {
                    healthy_ok = false;
                }
            }

            slow.reset();
            healthy.reset();
            server.waitConnDestroyed("echo#2", 2000);

            const auto snaps = server.snapshots();
            printSnapshots("slow_isolation", snaps);
            std::cout << "slow_isolation healthy_ok=" << healthy_ok
                      << " healthy_max_ms=" << max_ms << '\n';

            ok = slow_evicted &&
                 snaps.size() == 2 &&
                 snaps[0].io_tid != snaps[1].io_tid &&
                 snaps[0].high_water_hits >= 1 &&
                 snaps[0].closed_by_cap &&
                 snaps[0].peak_output_bytes <= cfg.max_output_bytes + big_frame.size() &&
                 snaps[0].map_erased && snaps[0].channel_removed && snaps[0].destroyed &&
                 healthy_ok &&
                 max_ms < 200 &&
                 snaps[1].frames_echoed == 5 &&
                 !snaps[1].closed_by_cap;
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

bool scenario_disconnect_cleanup() {
    muduo_mini::IoLoop base;
    ServerConfig cfg{2, 32 * 1024, 1024 * 1024, 16 * 1024};
    bool ok = false;

    {
        FramedEchoServer server(&base, 0, cfg);
        server.start();

        std::thread driver([&]() {
            {
                UniqueFd client = connectLoopback(server.port(), 16 * 1024);
                server.waitConnCount(1, 2000);

                // Trigger outputBuffer_ backlog without hitting hard cap, then RST mid-drain.
                const std::string chunk = makeFrame(std::string(32 * 1024, 'D'));
                for (int i = 0; i < 6; ++i) {
                    sendAll(client.get(), chunk);
                }
                server.waitPendingBytes("echo#1", 64 * 1024, 2000);

                linger lg{1, 0};
                ::setsockopt(client.get(), SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
            }

            const bool evicted = server.waitConnDestroyed("echo#1", 2000);
            const std::size_t active_after_rst = server.activeConnectionCount();

            // Verify server remains healthy for a fresh connection.
            UniqueFd probe = connectLoopback(server.port(), 16 * 1024);
            sendAll(probe.get(), makeFrame("still-alive"));
            const std::string probe_reply = recvFrame(probe.get());
            probe.reset();
            server.waitConnDestroyed("echo#2", 2000);

            const auto snaps = server.snapshots();
            printSnapshots("disconnect_cleanup", snaps);
            std::cout << "disconnect_cleanup active_after_rst=" << active_after_rst
                      << " probe_reply=" << probe_reply << '\n';

            ok = evicted &&
                 active_after_rst == 0 &&
                 probe_reply == "still-alive" &&
                 snaps.size() == 2 &&
                 snaps[0].pending_bytes_at_close > 0 &&
                 !snaps[0].closed_by_cap &&
                 snaps[0].map_erased &&
                 snaps[0].channel_removed &&
                 snaps[0].destroyed &&
                 snaps[1].destroyed;
            base.quit();
        });

        base.loop();
        driver.join();
    }
    return ok;
}

} // namespace

bool run_review_scenario(std::string_view name) {
    ::signal(SIGPIPE, SIG_IGN);
    if (name == "framing") {
        return scenario_framing();
    }
    if (name == "slow-isolation") {
        return scenario_slow_isolation();
    }
    if (name == "disconnect-cleanup") {
        return scenario_disconnect_cleanup();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
