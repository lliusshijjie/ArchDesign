// bench.cpp
//
// 基准：5 万次 submit -> lease dispatch -> fenced commit 循环。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>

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
    constexpr int kTasks = 2'000;
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 4);

    const auto t0 = Clock::now();
    for (int i = 0; i < kTasks; ++i) {
        (void)sched.submit({"k" + std::to_string(i), "p", "", 0, 2, 10, 500, i, 0}, i);
        const auto grants = sched.tick(i);
        for (const auto& g : grants) {
            (void)sched.finish_task(g, "ok", i);
        }
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 42 Bench ==\n"
              << "  " << kTasks << " submit+dispatch+fenced_commit: " << us << "us"
              << " (succeeded=" << sched.metrics().succeeded << ")\n";
}

}  // namespace archdesign::test
