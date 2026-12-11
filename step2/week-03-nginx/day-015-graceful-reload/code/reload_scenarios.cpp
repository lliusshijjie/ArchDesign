#include "reload_scenarios.hpp"
#include "control_channel.hpp"
#include "master_controller.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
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

class ScopedTempFile {
public:
    explicit ScopedTempFile(const std::string& content)
    {
        char tmpl[] = "/tmp/day015-cfg-XXXXXX";
        const int fd = ::mkstemp(tmpl);
        if (fd >= 0) {
            path_ = tmpl;
            std::size_t offset = 0;
            while (offset < content.size()) {
                const ssize_t n = ::write(fd, content.data() + offset, content.size() - offset);
                if (n > 0) {
                    offset += static_cast<std::size_t>(n);
                } else if (n < 0 && errno == EINTR) {
                    continue;
                } else {
                    break;
                }
            }
            ::close(fd);
        }
    }

    ~ScopedTempFile()
    {
        if (!path_.empty()) {
            ::unlink(path_.c_str());
        }
    }

    ScopedTempFile(const ScopedTempFile&) = delete;
    ScopedTempFile& operator=(const ScopedTempFile&) = delete;

    const std::string& path() const { return path_; }

private:
    std::string path_;
};

class ScopedFd {
public:
    explicit ScopedFd(int fd = -1) : fd_(fd) {}
    ~ScopedFd() { reset(); }

    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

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

int connectLoopback(std::uint16_t port)
{
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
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

bool readLineTimeout(int fd, std::string& line, int timeout_ms, bool& eof_seen)
{
    line.clear();
    eof_seen = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    while (true) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        const int remain = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());

        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, remain);
        if (pr < 0 && errno == EINTR) {
            continue;
        }
        if (pr <= 0) {
            return false;
        }

        char ch = 0;
        const ssize_t n = ::recv(fd, &ch, 1, 0);
        if (n == 1) {
            if (ch == '\n') {
                return true;
            }
            line.push_back(ch);
        } else if (n == 0) {
            eof_seen = true;
            return false;
        } else if (errno != EINTR) {
            return false;
        }
    }
}

bool sendFastRequest(std::uint16_t port, std::string& reply_out)
{
    ScopedFd cli(connectLoopback(port));
    if (cli.get() < 0) {
        return false;
    }
    const std::string req = "GET /fast\n";
    if (!writeAll(cli.get(), req.data(), req.size())) {
        return false;
    }
    bool eof = false;
    return readLineTimeout(cli.get(), reply_out, 2000, eof);
}

bool containsToken(const std::string& text, const std::string& token)
{
    return text.find(token) != std::string::npos;
}

int countGeneration(const std::vector<WorkerRecord>& workers, std::uint32_t gen)
{
    int count = 0;
    for (const auto& w : workers) {
        if (w.alive && w.generation == gen) {
            ++count;
        }
    }
    return count;
}

} // namespace

int runGracefulReloadTwoGenerations()
{
    std::cout << "=== Scenario 1: graceful_reload_two_generations ===\n";
    ScopedTempFile cfg_v1(
        "config_version = v1\n"
        "worker_processes = 1\n"
        "worker_shutdown_timeout_ms = 2000\n");
    ScopedTempFile cfg_v2(
        "config_version = v2\n"
        "worker_processes = 1\n"
        "worker_shutdown_timeout_ms = 2000\n");

    MasterController master;
    if (!master.start(cfg_v1.path())) {
        std::cerr << "FAIL: master.start(v1) failed\n";
        return 1;
    }

    const auto gen1_workers = master.aliveWorkers();
    if (gen1_workers.size() != 1) {
        std::cerr << "FAIL: expected 1 gen-1 worker\n";
        return 1;
    }
    const pid_t pid1 = gen1_workers[0].pid;

    ScopedFd slow_client(connectLoopback(master.port()));
    if (slow_client.get() < 0) {
        std::cerr << "FAIL: connect slow_client failed\n";
        return 1;
    }
    const std::string slow_req = "GET /slow 300\n";
    if (!writeAll(slow_client.get(), slow_req.data(), slow_req.size())) {
        std::cerr << "FAIL: write slow request failed\n";
        return 1;
    }

    std::string accepted_line;
    bool slow_eof = false;
    if (!readLineTimeout(slow_client.get(), accepted_line, 2000, slow_eof)) {
        std::cerr << "FAIL: did not receive ACCEPTED line for slow request\n";
        return 1;
    }
    std::cout << "[client slow] " << accepted_line << "\n";
    if (!containsToken(accepted_line, "ACCEPTED gen=1 pid=" + std::to_string(pid1) + " config=v1")) {
        std::cerr << "FAIL: unexpected slow ACCEPTED banner: " << accepted_line << "\n";
        return 1;
    }

    if (!master.reload(cfg_v2.path())) {
        std::cerr << "FAIL: master.reload(v2) failed\n";
        return 1;
    }
    master.reapAndSupervise(false);

    const auto overlap = master.aliveWorkers();
    if (countGeneration(overlap, 1) != 1 || countGeneration(overlap, 2) != 1) {
        std::cerr << "FAIL: expected both gen=1 and gen=2 alive during slow drain, got size="
                  << overlap.size() << "\n";
        return 1;
    }

    pid_t pid2 = -1;
    for (const auto& w : overlap) {
        if (w.generation == 2) {
            pid2 = w.pid;
        }
    }
    if (pid2 <= 0 || pid2 == pid1) {
        std::cerr << "FAIL: invalid gen-2 worker pid\n";
        return 1;
    }
    std::cout << "[overlap] gen1_pid=" << pid1 << " (exiting=1) gen2_pid=" << pid2 << " (active=1)\n";

    for (int i = 0; i < 3; ++i) {
        std::string fast_reply;
        if (!sendFastRequest(master.port(), fast_reply)) {
            std::cerr << "FAIL: fast request #" << i << " failed\n";
            return 1;
        }
        std::cout << "[client fast #" << i << "] " << fast_reply << "\n";
        if (!containsToken(fast_reply, "OK gen=2 pid=" + std::to_string(pid2) + " config=v2 path=/fast")) {
            std::cerr << "FAIL: fast request did not hit gen-2 worker: " << fast_reply << "\n";
            return 1;
        }
    }

    std::string done_line;
    if (!readLineTimeout(slow_client.get(), done_line, 2500, slow_eof)) {
        std::cerr << "FAIL: slow request failed to complete on gen-1\n";
        return 1;
    }
    std::cout << "[client slow] " << done_line << "\n";
    if (!containsToken(done_line, "DONE gen=1 pid=" + std::to_string(pid1) + " config=v1")) {
        std::cerr << "FAIL: slow DONE came from wrong worker: " << done_line << "\n";
        return 1;
    }
    slow_client.reset();

    const auto drain_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (std::chrono::steady_clock::now() < drain_deadline) {
        master.reapAndSupervise(false);
        if (countGeneration(master.aliveWorkers(), 1) == 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    const auto after_drain = master.aliveWorkers();
    if (countGeneration(after_drain, 1) != 0 || countGeneration(after_drain, 2) != 1 ||
        master.drainedWorkers() != 1) {
        std::cerr << "FAIL: gen-1 did not drain and exit cleanly\n";
        return 1;
    }

    for (const auto& w : master.snapshotWorkers()) {
        if (w.generation == 1 && (!WIFEXITED(w.exit_status) || WEXITSTATUS(w.exit_status) != 0)) {
            std::cerr << "FAIL: gen-1 exit status non-zero\n";
            return 1;
        }
    }

    std::cout << "PASS: Scenario 1 verified two-generation overlap, new->gen2 routing, slow->gen1 completion, and clean drain.\n";
    return 0;
}

int runInvalidConfigRollback()
{
    std::cout << "=== Scenario 2: invalid_config_rollback ===\n";
    ScopedTempFile cfg_v1(
        "config_version = v1\n"
        "worker_processes = 1\n"
        "worker_shutdown_timeout_ms = 1000\n");
    ScopedTempFile cfg_broken(
        "config_version = v2-broken\n"
        "worker_processes = 0\n"
        "worker_shutdown_timeout_ms = -10\n");

    MasterController master;
    if (!master.start(cfg_v1.path())) {
        std::cerr << "FAIL: master.start(v1) failed\n";
        return 1;
    }
    const pid_t pid1 = master.aliveWorkers().at(0).pid;

    std::string before_reply;
    if (!sendFastRequest(master.port(), before_reply) ||
        !containsToken(before_reply, "gen=1 pid=" + std::to_string(pid1) + " config=v1")) {
        std::cerr << "FAIL: baseline request failed\n";
        return 1;
    }
    std::cout << "[before invalid reload] " << before_reply << "\n";

    const bool reloaded = master.reload(cfg_broken.path());
    if (reloaded || master.reloadsFailed() != 1 || master.currentGeneration() != 1) {
        std::cerr << "FAIL: invalid config reload was not cleanly rejected\n";
        return 1;
    }

    const auto alive = master.aliveWorkers();
    if (alive.size() != 1 || alive[0].pid != pid1 || alive[0].generation != 1) {
        std::cerr << "FAIL: worker generation/pid changed after rejected reload\n";
        return 1;
    }

    std::string after_reply;
    if (!sendFastRequest(master.port(), after_reply) ||
        !containsToken(after_reply, "OK gen=1 pid=" + std::to_string(pid1) + " config=v1 path=/fast")) {
        std::cerr << "FAIL: service interrupted after rejected reload\n";
        return 1;
    }
    std::cout << "[after rejected reload] " << after_reply << "\n";
    std::cout << "PASS: Scenario 2 verified invalid config rejection with zero worker churn.\n";
    return 0;
}

int runTimeoutAndCrashRespawn()
{
    std::cout << "=== Scenario 3: timeout_and_crash_respawn ===\n";
    ScopedTempFile cfg_v1(
        "config_version = v1\n"
        "worker_processes = 1\n"
        "worker_shutdown_timeout_ms = 150\n");
    ScopedTempFile cfg_v2(
        "config_version = v2\n"
        "worker_processes = 1\n"
        "worker_shutdown_timeout_ms = 1500\n");

    MasterController master;
    if (!master.start(cfg_v1.path())) {
        std::cerr << "FAIL: master.start(v1) failed\n";
        return 1;
    }
    const pid_t pid1 = master.aliveWorkers().at(0).pid;

    ScopedFd stuck_client(connectLoopback(master.port()));
    if (stuck_client.get() < 0) {
        std::cerr << "FAIL: connect stuck_client failed\n";
        return 1;
    }
    const std::string stuck_req = "GET /slow 5000\n";
    if (!writeAll(stuck_client.get(), stuck_req.data(), stuck_req.size())) {
        std::cerr << "FAIL: write stuck slow request failed\n";
        return 1;
    }
    std::string accepted;
    bool eof = false;
    if (!readLineTimeout(stuck_client.get(), accepted, 2000, eof) ||
        !containsToken(accepted, "ACCEPTED gen=1 pid=" + std::to_string(pid1))) {
        std::cerr << "FAIL: stuck slow request was not accepted by gen-1\n";
        return 1;
    }
    std::cout << "[stuck slow client] " << accepted << "\n";

    if (!master.reload(cfg_v2.path())) {
        std::cerr << "FAIL: reload(v2) failed\n";
        return 1;
    }

    std::string fast_v2;
    if (!sendFastRequest(master.port(), fast_v2) || !containsToken(fast_v2, "gen=2") ||
        !containsToken(fast_v2, "config=v2")) {
        std::cerr << "FAIL: new fast request did not route to gen=2\n";
        return 1;
    }
    std::cout << "[new fast client] " << fast_v2 << "\n";

    const auto timeout_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    while (std::chrono::steady_clock::now() < timeout_deadline) {
        master.reapAndSupervise(false);
        if (countGeneration(master.aliveWorkers(), 1) == 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    if (countGeneration(master.aliveWorkers(), 1) != 0) {
        std::cerr << "FAIL: gen-1 did not exit after worker_shutdown_timeout_ms=150\n";
        return 1;
    }

    std::string trailing;
    bool closed_eof = false;
    const bool got_line = readLineTimeout(stuck_client.get(), trailing, 500, closed_eof);
    if (got_line || !closed_eof) {
        std::cerr << "FAIL: expected stuck client connection to be closed on shutdown timeout\n";
        return 1;
    }
    std::cout << "[stuck slow client] observed EOF after worker_shutdown_timeout_ms=150\n";
    stuck_client.reset();

    // Part B: simulate unexpected worker crash (SIGKILL) and verify master respawn.
    const pid_t pid2 = master.aliveWorkers().at(0).pid;
    ::kill(pid2, SIGKILL);

    const auto respawn_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (std::chrono::steady_clock::now() < respawn_deadline) {
        master.reapAndSupervise(true);
        if (master.respawnCount() >= 1 && countGeneration(master.aliveWorkers(), 2) == 1) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    const auto after_respawn = master.aliveWorkers();
    if (master.respawnCount() != 1 || after_respawn.size() != 1 || after_respawn[0].pid == pid2) {
        std::cerr << "FAIL: master did not respawn crashed gen-2 worker\n";
        return 1;
    }
    const pid_t pid3 = after_respawn[0].pid;

    std::string after_crash_reply;
    if (!sendFastRequest(master.port(), after_crash_reply) ||
        !containsToken(after_crash_reply, "OK gen=2 pid=" + std::to_string(pid3) + " config=v2")) {
        std::cerr << "FAIL: request after worker respawn failed: " << after_crash_reply << "\n";
        return 1;
    }
    std::cout << "[after SIGKILL respawn] " << after_crash_reply << "\n";
    std::cout << "PASS: Scenario 3 verified worker_shutdown_timeout forced drain and crash respawn.\n";
    return 0;
}

int runAllScenarios()
{
    if (runGracefulReloadTwoGenerations() != 0) {
        return 1;
    }
    if (runInvalidConfigRollback() != 0) {
        return 1;
    }
    if (runTimeoutAndCrashRespawn() != 0) {
        return 1;
    }
    return 0;
}
