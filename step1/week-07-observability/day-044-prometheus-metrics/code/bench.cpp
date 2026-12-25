// bench.cpp
//
// 基准：20 万次 Histogram 观测 + 分位数计算。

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
    constexpr int kObs = 200'000;
    Histogram h({1, 5, 10, 25, 50, 100, 250, 500, 1000});

    const auto t0 = Clock::now();
    for (int i = 0; i < kObs; ++i) h.observe(static_cast<double>(i % 200));
    const double p99 = h.quantile(0.99);
    const auto us = elapsed_us(t0);

    std::cout << "== Day 44 Bench ==\n"
              << "  " << kObs << " histogram observes: " << us << "us (p99=" << p99 << "ms)\n";
}

}  // namespace archdesign::test
