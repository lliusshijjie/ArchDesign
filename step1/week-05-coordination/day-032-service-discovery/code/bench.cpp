// bench.cpp
//
// 基准：20 万次负载均衡选点（RoundRobin / Smooth WRR / P2C），20 个节点。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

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
    constexpr int kPicks = 200'000;
    std::vector<Endpoint> eps;
    for (int i = 0; i < 20; ++i) {
        eps.push_back(Endpoint{"n" + std::to_string(i), "10.0.0." + std::to_string(i), "zone-a",
                               (i % 4) + 1, true});
    }

    auto bench_policy = [&](const char* name, LbPolicy policy) {
        LoadBalancer lb(policy, 42);
        std::size_t sink = 0;
        const auto start = Clock::now();
        for (int i = 0; i < kPicks; ++i) {
            sink += lb.pick(eps).size();
        }
        std::cout << "  " << name << ": " << elapsed_us(start) << "us (sink=" << sink << ")\n";
    };

    std::cout << "== Day 32 Bench (" << kPicks << " picks, 20 endpoints) ==\n";
    bench_policy("RoundRobin", LbPolicy::RoundRobin);
    bench_policy("SmoothWRR ", LbPolicy::SmoothWeightedRR);
    bench_policy("P2C       ", LbPolicy::PowerOfTwoChoices);
}

}  // namespace archdesign::test
