// bench.cpp
//
// Day 54 DRR 公平队列吞吐基准。

#include <chrono>
#include <iostream>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    WeightedFairQueue q(10);
    std::vector<TenantId> tenants;
    for (int i = 0; i < 8; ++i) {
        TenantId t = "t" + std::to_string(i);
        q.register_tenant(t, (i % 2) + 1, 200000);
        tenants.push_back(t);
    }

    constexpr int kOps = 100000;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kOps; ++i) {
        q.enqueue({tenants[static_cast<std::size_t>(i & 7)], i, 10});
    }
    int popped = 0;
    while (auto p = q.dequeue()) {
        ++popped;
    }
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-054 DRR queue: " << (kOps + popped) << " enq/deq ops in "
              << elapsed_ms << " ms\n";
}

}  // namespace archdesign::test
