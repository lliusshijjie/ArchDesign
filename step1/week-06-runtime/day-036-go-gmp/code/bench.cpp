// bench.cpp
//
// 基准：4 个 P 调度 2 万个轻量化 goroutine（含 work stealing）。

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
    constexpr int kGs = 20'000;
    SchedulerConfig cfg;
    cfg.num_p = 4;
    cfg.local_q_cap = 256;
    GmpScheduler sched(cfg);

    const auto t0 = Clock::now();
    for (int i = 0; i < kGs; ++i) (void)sched.spawn(2, i % 4);
    const int ticks = sched.run_until_idle(200'000);
    const auto us = elapsed_us(t0);

    std::cout << "== Day 36 Bench ==\n"
              << "  " << kGs << " goroutines: " << us << "us, ticks=" << ticks
              << ", completed=" << sched.metrics().completed
              << ", steals=" << sched.metrics().steals << "\n";
}

}  // namespace archdesign::test
