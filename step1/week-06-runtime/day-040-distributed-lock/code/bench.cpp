// bench.cpp
//
// 基准：10 万次 etcd 加锁/受保护写入/解锁循环。

#include <chrono>
#include <cstddef>
#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}
}  // namespace

void run_bench() {
    constexpr int kOps = 100'000;
    EtcdLockService etcd;
    FencedStorage storage;
    const LeaseId lease = etcd.grant_lease(10'000'000, 0);

    const auto t0 = Clock::now();
    int ok = 0;
    for (int i = 0; i < kOps; ++i) {
        const LockResult r = etcd.try_lock("k", "w", lease, i);
        if (r.acquired && storage.write_fenced("k", "v", r.fencing_token) == WriteStatus::Ok &&
            etcd.unlock("k", "w", lease, i)) {
            ++ok;
        }
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 40 Bench ==\n"
              << "  " << kOps << " lock+fenced_write+unlock: " << us << "us (ok=" << ok
              << ", last_token=" << storage.last_token("k") << ")\n";
}

}  // namespace archdesign::test
