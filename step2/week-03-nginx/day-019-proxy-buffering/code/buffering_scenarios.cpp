#include "buffering_scenarios.hpp"
#include "event_pipe.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

constexpr std::size_t kPayloadBytes = 256 * 1024;

std::vector<char> makeDeterministicPayload()
{
    std::vector<char> data(kPayloadBytes);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<char>('A' + ((i * 7 + (i >> 8)) % 26));
    }
    return data;
}

std::uint64_t fnv1a64(const char* data, std::size_t len, std::uint64_t seed = 14695981039346656037ULL)
{
    std::uint64_t h = seed;
    for (std::size_t i = 0; i < len; ++i) {
        h ^= static_cast<std::uint8_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

void tuneSmallSocketBuf(int fd, int bytes)
{
    ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
    ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
}

struct TransferRunResult {
    PipeStats pipe;
    std::size_t client_bytes = 0;
    std::uint64_t expected_hash = 0;
    std::uint64_t actual_hash = 0;
    double producer_elapsed_ms = 0.0;
};

TransferRunResult runBufferedTransfer(const PipeConfig& cfg,
                                      int initial_stall_ms,
                                      int per_8k_sleep_ms)
{
    TransferRunResult out;
    const std::vector<char> payload = makeDeterministicPayload();
    out.expected_hash = fnv1a64(payload.data(), payload.size());

    int up_sv[2] = {-1, -1};
    int down_sv[2] = {-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, up_sv) != 0 ||
        ::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, down_sv) != 0) {
        return out;
    }

    tuneSmallSocketBuf(up_sv[0], 4096);
    tuneSmallSocketBuf(up_sv[1], 4096);
    tuneSmallSocketBuf(down_sv[0], 4096);
    tuneSmallSocketBuf(down_sv[1], 4096);

    const auto start_tp = std::chrono::steady_clock::now();

    std::thread producer([&]() {
        std::size_t off = 0;
        while (off < payload.size()) {
            const ssize_t n = ::send(up_sv[0], payload.data() + off, payload.size() - off, MSG_NOSIGNAL);
            if (n > 0) {
                off += static_cast<std::size_t>(n);
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        ::shutdown(up_sv[0], SHUT_WR);
        ::close(up_sv[0]);
        const auto end_tp = std::chrono::steady_clock::now();
        out.producer_elapsed_ms = std::chrono::duration<double, std::milli>(end_tp - start_tp).count();
    });

    std::thread consumer([&]() {
        if (initial_stall_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(initial_stall_ms));
        }
        std::uint64_t hash = 14695981039346656037ULL;
        std::size_t total = 0;
        std::size_t since_sleep = 0;
        char buf[4096];
        while (true) {
            const ssize_t n = ::recv(down_sv[1], buf, sizeof(buf), 0);
            if (n > 0) {
                hash = fnv1a64(buf, static_cast<std::size_t>(n), hash);
                total += static_cast<std::size_t>(n);
                since_sleep += static_cast<std::size_t>(n);
                if (per_8k_sleep_ms > 0 && since_sleep >= 8192) {
                    since_sleep = 0;
                    std::this_thread::sleep_for(std::chrono::milliseconds(per_8k_sleep_ms));
                }
            } else if (n == 0) {
                break;
            } else if (errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        ::close(down_sv[1]);
        out.client_bytes = total;
        out.actual_hash = hash;
    });

    out.pipe = EventPipe::run(up_sv[1], down_sv[0], cfg);

    producer.join();
    consumer.join();
    return out;
}

} // namespace

int runFastInMemoryScenario()
{
    std::cout << "=== Scenario 1: fast_downstream_in_memory ===\n";
    PipeConfig cfg;
    cfg.buf_size = 4096;
    cfg.max_mem_buffers = 8; // 32 KiB RAM cap
    cfg.max_temp_file_size = 512 * 1024;

    const TransferRunResult res = runBufferedTransfer(cfg, 0, 0);
    std::cout << "[fast in-memory] ok=" << res.pipe.ok
              << " bytes=" << res.client_bytes
              << " peak_mem=" << res.pipe.peak_mem_bytes
              << " temp_written=" << res.pipe.temp_bytes_written
              << " temp_created=" << res.pipe.temp_file_created
              << " up_pauses=" << res.pipe.upstream_read_pauses
              << " up_ms=" << static_cast<int>(res.pipe.upstream_done_ms)
              << " down_ms=" << static_cast<int>(res.pipe.downstream_done_ms) << "\n";

    if (!res.pipe.ok ||
        res.client_bytes != kPayloadBytes ||
        res.actual_hash != res.expected_hash ||
        res.pipe.temp_file_created ||
        res.pipe.temp_bytes_written != 0 ||
        res.pipe.peak_mem_bytes > cfg.buf_size * cfg.max_mem_buffers) {
        std::cerr << "FAIL: fast downstream path unexpectedly spilled or corrupted bytes\n";
        return 1;
    }

    std::cout << "PASS: Scenario 1 verified fast downstream transfers zero disk spill within RAM cap.\n";
    return 0;
}

int runSlowTempSpillScenario()
{
    std::cout << "=== Scenario 2: slow_downstream_temp_spill ===\n";
    PipeConfig cfg;
    cfg.buf_size = 4096;
    cfg.max_mem_buffers = 4; // 16 KiB strict RAM cap
    cfg.max_temp_file_size = 512 * 1024;

    const TransferRunResult res = runBufferedTransfer(cfg, 40, 4);
    const bool temp_unlinked = !res.pipe.temp_file_path.empty() &&
                               (::access(res.pipe.temp_file_path.c_str(), F_OK) != 0);

    std::cout << "[slow temp-spill] ok=" << res.pipe.ok
              << " bytes=" << res.client_bytes
              << " peak_mem=" << res.pipe.peak_mem_bytes
              << " temp_written=" << res.pipe.temp_bytes_written
              << " temp_unlinked=" << temp_unlinked
              << " down_eagain=" << res.pipe.downstream_eagain_count
              << " up_pauses=" << res.pipe.upstream_read_pauses
              << " up_ms=" << static_cast<int>(res.pipe.upstream_done_ms)
              << " down_ms=" << static_cast<int>(res.pipe.downstream_done_ms) << "\n";

    if (!res.pipe.ok ||
        res.client_bytes != kPayloadBytes ||
        res.actual_hash != res.expected_hash ||
        res.pipe.peak_mem_bytes > cfg.buf_size * cfg.max_mem_buffers ||
        !res.pipe.temp_file_created ||
        res.pipe.temp_bytes_written == 0 ||
        res.pipe.downstream_eagain_count == 0 ||
        res.pipe.upstream_done_ms + 30.0 >= res.pipe.downstream_done_ms ||
        !temp_unlinked) {
        std::cerr << "FAIL: slow downstream temp spill did not free upstream early or violated FIFO/unlink\n";
        return 1;
    }

    std::cout << "PASS: Scenario 2 verified bounded RAM, FIFO temp spill, early upstream close, and cleanup.\n";
    return 0;
}

int runSlowBackpressureNoTempScenario()
{
    std::cout << "=== Scenario 3: slow_downstream_no_temp_backpressure ===\n";
    PipeConfig cfg;
    cfg.buf_size = 4096;
    cfg.max_mem_buffers = 4; // 16 KiB strict RAM cap
    cfg.max_temp_file_size = 0; // Disable disk spill -> exert backpressure on upstream!

    const TransferRunResult res = runBufferedTransfer(cfg, 40, 4);
    std::cout << "[slow no-temp backpressure] ok=" << res.pipe.ok
              << " bytes=" << res.client_bytes
              << " peak_mem=" << res.pipe.peak_mem_bytes
              << " temp_written=" << res.pipe.temp_bytes_written
              << " down_eagain=" << res.pipe.downstream_eagain_count
              << " up_pauses=" << res.pipe.upstream_read_pauses
              << " up_ms=" << static_cast<int>(res.pipe.upstream_done_ms)
              << " down_ms=" << static_cast<int>(res.pipe.downstream_done_ms) << "\n";

    if (!res.pipe.ok ||
        res.client_bytes != kPayloadBytes ||
        res.actual_hash != res.expected_hash ||
        res.pipe.peak_mem_bytes > cfg.buf_size * cfg.max_mem_buffers ||
        res.pipe.temp_file_created ||
        res.pipe.temp_bytes_written != 0 ||
        res.pipe.upstream_read_pauses == 0 ||
        res.pipe.downstream_eagain_count == 0 ||
        res.pipe.upstream_done_ms < 80.0) {
        std::cerr << "FAIL: disabling temp file did not propagate backpressure to pause upstream reads\n";
        return 1;
    }

    std::cout << "PASS: Scenario 3 verified backpressure pauses upstream EPOLLIN under strict RAM cap without disk.\n";
    return 0;
}

int runAllScenarios()
{
    if (runFastInMemoryScenario() != 0) {
        return 1;
    }
    if (runSlowTempSpillScenario() != 0) {
        return 1;
    }
    if (runSlowBackpressureNoTempScenario() != 0) {
        return 1;
    }
    return 0;
}
