#include "review_scenarios.hpp"
#include "proxy_master.hpp"
#include "review_upstream.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

class ScopedCfgFile {
public:
    explicit ScopedCfgFile(const std::string& content)
    {
        char tmpl[] = "/tmp/day021-cfg-XXXXXX";
        const int fd = ::mkstemp(tmpl);
        if (fd >= 0) {
            path_ = tmpl;
            std::size_t off = 0;
            while (off < content.size()) {
                const ssize_t n = ::write(fd, content.data() + off, content.size() - off);
                if (n > 0) {
                    off += static_cast<std::size_t>(n);
                } else if (n < 0 && errno == EINTR) {
                    continue;
                } else {
                    break;
                }
            }
            ::close(fd);
        }
    }
    ~ScopedCfgFile()
    {
        if (!path_.empty()) {
            ::unlink(path_.c_str());
        }
    }
    ScopedCfgFile(const ScopedCfgFile&) = delete;
    ScopedCfgFile& operator=(const ScopedCfgFile&) = delete;
    const std::string& path() const { return path_; }

private:
    std::string path_;
};

class ScopedSocket {
public:
    explicit ScopedSocket(int fd = -1) : fd_(fd) {}
    ~ScopedSocket() { reset(); }
    ScopedSocket(const ScopedSocket&) = delete;
    ScopedSocket& operator=(const ScopedSocket&) = delete;
    int get() const { return fd_; }
    void reset(int next = -1)
    {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = next;
    }

private:
    int fd_ = -1;
};

int connectLoopback(std::uint16_t port, int rcvbuf_bytes = 0)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    if (rcvbuf_bytes > 0) {
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf_bytes, sizeof(rcvbuf_bytes));
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool sendRequest(int fd, const std::string& path, const std::string& token)
{
    std::ostringstream oss;
    oss << "GET " << path << " HTTP/1.1\r\n"
        << "Host: proxy.local\r\n"
        << "X-Auth-Token: " << token << "\r\n"
        << "Connection: close\r\n\r\n";
    const std::string req = oss.str();
    std::size_t off = 0;
    while (off < req.size()) {
        const ssize_t n = ::send(fd, req.data() + off, req.size() - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool readUntilHeaders(int fd, std::string& hdr_out, std::string& initial_body, int timeout_ms)
{
    std::string acc;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buf[2048];
    while (std::chrono::steady_clock::now() < deadline) {
        const int remain = std::max(
            1,
            static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()).count()));
        pollfd pfd{fd, POLLIN, 0};
        const int pr = ::poll(&pfd, 1, remain);
        if (pr <= 0) {
            return false;
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            acc.append(buf, static_cast<std::size_t>(n));
            const std::size_t sep = acc.find("\r\n\r\n");
            if (sep != std::string::npos) {
                hdr_out = acc.substr(0, sep + 4);
                initial_body = acc.substr(sep + 4);
                return true;
            }
        } else if (n == 0) {
            return false;
        } else if (errno != EINTR) {
            return false;
        }
    }
    return false;
}

std::string readAllHttp(std::uint16_t port, const std::string& path, const std::string& token)
{
    ScopedSocket sock(connectLoopback(port));
    if (sock.get() < 0 || !sendRequest(sock.get(), path, token)) {
        return "";
    }
    std::string resp;
    char buf[4096];
    while (true) {
        pollfd pfd{sock.get(), POLLIN, 0};
        if (::poll(&pfd, 1, 2000) <= 0) {
            break;
        }
        const ssize_t n = ::recv(sock.get(), buf, sizeof(buf), 0);
        if (n > 0) {
            resp.append(buf, static_cast<std::size_t>(n));
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    return resp;
}

bool contains(const std::string& hay, const std::string& needle)
{
    return hay.find(needle) != std::string::npos;
}

std::string makeConfigText(const std::string& ver,
                           int workers,
                           int shutdown_ms,
                           std::uint16_t up_port,
                           std::size_t max_mem,
                           std::size_t max_temp,
                           const std::string& token,
                           const std::string& tag)
{
    std::ostringstream oss;
    oss << "config_version = " << ver << "\n"
        << "worker_processes = " << workers << "\n"
        << "worker_shutdown_timeout_ms = " << shutdown_ms << "\n"
        << "upstream_port = " << up_port << "\n"
        << "max_mem_bytes = " << max_mem << "\n"
        << "max_temp_file_size = " << max_temp << "\n"
        << "required_token = " << token << "\n"
        << "filter_tag = " << tag << "\n";
    return oss.str();
}

int countGen(const std::vector<ProxyWorkerRecord>& workers, std::uint32_t gen)
{
    int c = 0;
    for (const auto& w : workers) {
        if (w.alive && w.generation == gen) {
            ++c;
        }
    }
    return c;
}

} // namespace

int runReloadUnderSlowClientScenario()
{
    std::cout << "=== Scenario 1: reload_under_slow_client ===\n";
    ReviewBackendServer backend;
    if (!backend.start()) {
        std::cerr << "FAIL: ReviewBackendServer start failed\n";
        return 1;
    }

    const std::string expected_large = ReviewBackendServer::makeLargePayload();
    const std::uint64_t expected_hash =
        ReviewBackendServer::fnv1a64(expected_large.data(), expected_large.size());

    ScopedCfgFile cfg_v1(makeConfigText("v1", 1, 2000, backend.port(), 16384, 1048576, "secret-token", "tag-v1"));
    ScopedCfgFile cfg_v2(makeConfigText("v2", 1, 2000, backend.port(), 16384, 1048576, "secret-token", "tag-v2"));

    ProxyMaster master;
    if (!master.start(cfg_v1.path())) {
        std::cerr << "FAIL: ProxyMaster start(v1) failed\n";
        return 1;
    }
    const pid_t pid1 = master.aliveWorkers().at(0).pid;

    ScopedSocket slow_sock(connectLoopback(master.port(), 4096));
    if (slow_sock.get() < 0 || !sendRequest(slow_sock.get(), "/large", "secret-token")) {
        std::cerr << "FAIL: slow client failed to send /large request\n";
        return 1;
    }

    std::string slow_hdr, slow_body;
    if (!readUntilHeaders(slow_sock.get(), slow_hdr, slow_body, 2000) ||
        !contains(slow_hdr, "X-Proxy-Gen: 1") ||
        !contains(slow_hdr, "X-Filter-Tag: tag-v1")) {
        std::cerr << "FAIL: slow client did not get Gen-1 response headers\n";
        return 1;
    }
    std::cout << "[slow client] received Gen-1 headers (pid=" << pid1 << ", tag=tag-v1), pausing mid-stream\n";

    if (!master.reload(cfg_v2.path())) {
        std::cerr << "FAIL: master.reload(v2) failed\n";
        return 1;
    }
    master.reapExited();

    const auto overlap = master.aliveWorkers();
    if (countGen(overlap, 1) != 1 || countGen(overlap, 2) != 1) {
        std::cerr << "FAIL: expected both Gen-1 and Gen-2 alive while slow client in flight\n";
        return 1;
    }
    std::cout << "[overlap] gen1_alive=1 gen2_alive=1\n";

    // New authorized request goes to Gen-2 with tag-v2; unauthorized gets 403 from Gen-2.
    const std::string fast_v2 = readAllHttp(master.port(), "/fast", "secret-token");
    const std::string unauth_v2 = readAllHttp(master.port(), "/fast", "wrong-token");
    std::cout << "[new client /fast] gen2_tag=" << contains(fast_v2, "X-Filter-Tag: tag-v2")
              << " gen2_header=" << contains(fast_v2, "X-Proxy-Gen: 2")
              << " fast_ok=" << contains(fast_v2, "fast_ok")
              << " bad_token_403=" << contains(unauth_v2, "403 Forbidden") << "\n";

    if (!contains(fast_v2, "X-Proxy-Gen: 2") || !contains(fast_v2, "X-Filter-Tag: tag-v2") ||
        !contains(fast_v2, "fast_ok") || !contains(unauth_v2, "403 Forbidden") ||
        !contains(unauth_v2, "X-Proxy-Gen: 2")) {
        std::cerr << "FAIL: Gen-2 routing, header filter, or ACCESS 403 failed\n";
        return 1;
    }

    // Slow client resumes draining 512 KiB from Gen-1 (spill + memory) cleanly.
    char buf[4096];
    while (slow_body.size() < expected_large.size()) {
        pollfd pfd{slow_sock.get(), POLLIN, 0};
        if (::poll(&pfd, 1, 2500) <= 0) {
            break;
        }
        const ssize_t n = ::recv(slow_sock.get(), buf, sizeof(buf), 0);
        if (n > 0) {
            slow_body.append(buf, static_cast<std::size_t>(n));
            if (slow_body.size() % (64 * 1024) < static_cast<std::size_t>(n)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    slow_sock.reset();

    const std::uint64_t actual_hash =
        ReviewBackendServer::fnv1a64(slow_body.data(), slow_body.size());
    std::cout << "[slow client done] bytes=" << slow_body.size()
              << " hash_match=" << (actual_hash == expected_hash) << "\n";
    if (slow_body.size() != expected_large.size() || actual_hash != expected_hash) {
        std::cerr << "FAIL: slow client /large payload corrupted or truncated\n";
        return 1;
    }

    const auto drain_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (std::chrono::steady_clock::now() < drain_deadline) {
        master.reapExited();
        if (countGen(master.aliveWorkers(), 1) == 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    if (countGen(master.aliveWorkers(), 1) != 0 || master.drainedWorkers() != 1) {
        std::cerr << "FAIL: Gen-1 did not drain and exit cleanly\n";
        return 1;
    }

    master.stopAll();
    backend.stop();
    std::cout << "PASS: Scenario 1 verified end-to-end reload under slow 512KiB download + Gen-2 routing.\n";
    return 0;
}

int runInvalidConfigAndBadUpstreamScenario()
{
    std::cout << "=== Scenario 2: invalid_config_and_bad_upstream ===\n";
    ReviewBackendServer backend;
    if (!backend.start()) {
        return 1;
    }
    const std::uint16_t dead_port = reserveClosedLoopbackPort();

    ScopedCfgFile cfg_v1(makeConfigText("v1", 1, 1000, backend.port(), 16384, 65536, "tok", "tag-v1"));
    ScopedCfgFile cfg_invalid(makeConfigText("v-bad", 0, 1000, backend.port(), 128, 0, "tok", "tag-bad"));
    ScopedCfgFile cfg_dead_up(makeConfigText("v2-dead", 1, 1000, dead_port, 16384, 0, "tok", "tag-v2"));

    ProxyMaster master;
    if (!master.start(cfg_v1.path())) {
        return 1;
    }
    const pid_t pid1 = master.aliveWorkers().at(0).pid;

    // Part A: invalid config rejected with zero Gen-1 disruption.
    const bool bad_ok = master.reload(cfg_invalid.path());
    const std::string after_bad = readAllHttp(master.port(), "/fast", "tok");
    std::cout << "[bad config] reload_ok=" << bad_ok
              << " gen=" << master.currentGeneration()
              << " still_pid1=" << (master.aliveWorkers().at(0).pid == pid1)
              << " fast_200=" << contains(after_bad, "200 OK") << "\n";
    if (bad_ok || master.currentGeneration() != 1 || master.reloadsFailed() != 1 ||
        master.aliveWorkers().at(0).pid != pid1 || !contains(after_bad, "X-Proxy-Gen: 1") ||
        !contains(after_bad, "fast_ok")) {
        std::cerr << "FAIL: invalid config affected running Gen-1 worker\n";
        return 1;
    }

    // Part B: valid config pointing to closed port -> Gen-2 serves 502 Bad Gateway cleanly.
    if (!master.reload(cfg_dead_up.path())) {
        std::cerr << "FAIL: reload to v2-dead failed\n";
        return 1;
    }
    const std::string resp_502 = readAllHttp(master.port(), "/fast", "tok");
    std::cout << "[dead upstream] gen2_502=" << contains(resp_502, "502 Bad Gateway")
              << " gen2_hdr=" << contains(resp_502, "X-Proxy-Gen: 2") << "\n";
    if (!contains(resp_502, "502 Bad Gateway") || !contains(resp_502, "X-Proxy-Gen: 2")) {
        std::cerr << "FAIL: dead upstream did not return 502 from Gen-2\n";
        return 1;
    }

    master.stopAll();
    backend.stop();
    std::cout << "PASS: Scenario 2 verified bad-config rollback and 502 upstream isolation.\n";
    return 0;
}

int runSlowClientShutdownTimeoutScenario()
{
    std::cout << "=== Scenario 3: slow_client_shutdown_timeout ===\n";
    ReviewBackendServer backend;
    if (!backend.start()) {
        return 1;
    }

    // Use max_temp_file_size = 0 (RAM backpressure) and short worker_shutdown_timeout_ms = 150.
    ScopedCfgFile cfg_v1(makeConfigText("v1", 1, 150, backend.port(), 16384, 0, "tok", "tag-v1"));
    ScopedCfgFile cfg_v2(makeConfigText("v2", 1, 1500, backend.port(), 16384, 0, "tok", "tag-v2"));

    ProxyMaster master;
    if (!master.start(cfg_v1.path())) {
        return 1;
    }

    ScopedSocket stuck_sock(connectLoopback(master.port(), 4096));
    if (stuck_sock.get() < 0 || !sendRequest(stuck_sock.get(), "/large", "tok")) {
        return 1;
    }

    std::string stuck_hdr, partial;
    if (!readUntilHeaders(stuck_sock.get(), stuck_hdr, partial, 2000) ||
        !contains(stuck_hdr, "X-Proxy-Gen: 1")) {
        std::cerr << "FAIL: stuck client failed to receive Gen-1 headers\n";
        return 1;
    }
    std::cout << "[stuck client] got Gen-1 headers, stopped reading\n";

    if (!master.reload(cfg_v2.path())) {
        std::cerr << "FAIL: reload(v2) failed\n";
        return 1;
    }

    const std::string gen2_fast = readAllHttp(master.port(), "/fast", "tok");
    if (!contains(gen2_fast, "X-Proxy-Gen: 2") || !contains(gen2_fast, "fast_ok")) {
        std::cerr << "FAIL: Gen-2 /fast failed while Gen-1 had stuck client\n";
        return 1;
    }
    std::cout << "[gen2 fast] served 200 OK while Gen-1 draining stuck client\n";

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    while (std::chrono::steady_clock::now() < deadline) {
        master.reapExited();
        if (countGen(master.aliveWorkers(), 1) == 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    if (countGen(master.aliveWorkers(), 1) != 0) {
        std::cerr << "FAIL: Gen-1 did not exit on worker_shutdown_timeout_ms=150\n";
        return 1;
    }

    // Drain whatever kernel buffered, then expect premature EOF well below 128 KiB.
    char buf[4096];
    std::size_t total_got = partial.size();
    bool saw_eof = false;
    while (true) {
        pollfd pfd{stuck_sock.get(), POLLIN, 0};
        if (::poll(&pfd, 1, 500) <= 0) {
            break;
        }
        const ssize_t n = ::recv(stuck_sock.get(), buf, sizeof(buf), 0);
        if (n > 0) {
            total_got += static_cast<std::size_t>(n);
        } else if (n == 0) {
            saw_eof = true;
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    stuck_sock.reset();

    std::cout << "[stuck client] saw_eof=" << saw_eof
              << " received_bytes=" << total_got
              << " (< " << ReviewBackendServer::kLargePayloadBytes << ")\n";
    if (!saw_eof || total_got >= ReviewBackendServer::kLargePayloadBytes) {
        std::cerr << "FAIL: expected premature EOF on stuck slow client after shutdown timeout\n";
        return 1;
    }

    master.stopAll();
    backend.stop();
    std::cout << "PASS: Scenario 3 verified worker_shutdown_timeout tears down stuck client cleanly.\n";
    return 0;
}

int runAllScenarios()
{
    if (runReloadUnderSlowClientScenario() != 0) {
        return 1;
    }
    if (runInvalidConfigAndBadUpstreamScenario() != 0) {
        return 1;
    }
    if (runSlowClientShutdownTimeoutScenario() != 0) {
        return 1;
    }
    return 0;
}
