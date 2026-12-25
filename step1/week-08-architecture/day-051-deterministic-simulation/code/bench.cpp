// bench.cpp
//
// Day 51 确定性种子扫描基准。

#include <chrono>
#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    constexpr std::uint64_t kSeeds = 200;
    const auto start = std::chrono::steady_clock::now();
    std::size_t passed = 0;
    for (std::uint64_t s = 1; s <= kSeeds; ++s) {
        if (run_replicated_register_sim(s, false).check.ok) {
            ++passed;
        }
    }
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-051 simulation sweep: " << kSeeds << " seeds in " << elapsed_ms
              << " ms (passed=" << passed << ")\n";
}

}  // namespace archdesign::test
