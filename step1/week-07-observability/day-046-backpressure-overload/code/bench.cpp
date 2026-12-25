// bench.cpp
//
// 基准：20 万次有界队列进出 + Vegas 并发更新。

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
    SheddingQueue q(64, DropPolicy::DropTail);
    VegasLimiter vegas({16.0, 2.0, 64.0, 3.0, 6.0});

    const auto t0 = Clock::now();
    int done = 0;
    for (int i = 0; i < kOps; ++i) {
        if (q.enqueue({static_cast<std::uint64_t>(i), Priority::Normal, i, i + 1000})) {
            auto item = q.dequeue(i);
            if (item.has_value() && vegas.try_acquire()) {
                vegas.on_complete(10 + (i % 5));
                ++done;
            }
        }
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 46 Bench ==\n"
              << "  " << kOps << " queue+vegas ops: " << us << "us (done=" << done
              << ", final_limit=" << vegas.limit() << ")\n";
}

}  // namespace archdesign::test
