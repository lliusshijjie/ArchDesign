// bench.cpp
//
// Day 55 有界线程池提交与排空基准。

#include <atomic>
#include <chrono>
#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    constexpr int kTasks = 20000;
    std::atomic<int> done{0};
    const auto start = std::chrono::steady_clock::now();
    {
        Executor exec(4, 4096, RejectPolicy::CallerRuns);
        for (int i = 0; i < kTasks; ++i) {
            exec.submit([&]() { done.fetch_add(1, std::memory_order_relaxed); });
        }
        exec.shutdown();
    }
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-055 executor: " << kTasks << " tasks drained in " << elapsed_ms
              << " ms (done=" << done.load() << ")\n";
}

}  // namespace archdesign::test
