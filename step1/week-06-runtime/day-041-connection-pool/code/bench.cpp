// bench.cpp
//
// 基准：20 万次 ThreadLocal 快路径借用/归还。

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
    constexpr int kOps = 200'000;
    PoolConfig cfg;
    cfg.min_idle = 2;
    cfg.max_size = 4;
    cfg.alive_bypass_window_ms = 500;
    ConnectionPool pool(cfg, 0);

    const auto t0 = Clock::now();
    int ok = 0;
    for (int i = 0; i < kOps; ++i) {
        auto c = pool.borrow(0, i);
        if (c.has_value()) {
            ++ok;
            c->close(i);
        }
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 41 Bench ==\n"
              << "  " << kOps << " borrow+return: " << us << "us (ok=" << ok
              << ", tl_hits=" << pool.metrics().tl_hits
              << ", validation_skipped=" << pool.metrics().validation_skipped << ")\n";
}

}  // namespace archdesign::test
