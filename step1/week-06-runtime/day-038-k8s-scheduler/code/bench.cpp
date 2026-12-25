// bench.cpp
//
// 基准：在 100 个节点上调度 5000 个 Pod（Filter + Score + Optimistic Bind）。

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
    constexpr int kNodes = 100;
    constexpr int kPods = 5'000;

    ClusterCache cache;
    for (int i = 0; i < kNodes; ++i) {
        Node n;
        n.name = "n-" + std::to_string(i);
        n.zone = "z-" + std::to_string(i % 3);
        n.allocatable = {100'000, 100'000};
        cache.add_node(n);
    }

    KubeScheduler sched(cache);
    for (int i = 0; i < kPods; ++i) {
        sched.enqueue(Pod{"p-" + std::to_string(i), i % 10, {100, 100}, {}, {}, "svc", "", ""});
    }

    const auto t0 = Clock::now();
    const auto results = sched.schedule_all();
    const auto us = elapsed_us(t0);

    std::cout << "== Day 38 Bench ==\n"
              << "  " << kPods << " pods on " << kNodes << " nodes: " << us << "us"
              << " (scheduled=" << results.size() << ")\n";
}

}  // namespace archdesign::test
