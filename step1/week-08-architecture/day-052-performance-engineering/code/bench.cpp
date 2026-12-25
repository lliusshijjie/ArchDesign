// bench.cpp
//
// Day 52 HdrHistogram 吞吐基准。

#include <chrono>
#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    HdrHistogram hist(1, 10000000, 16);
    constexpr std::uint64_t kOps = 200000;
    const auto start = std::chrono::steady_clock::now();
    for (std::uint64_t i = 0; i < kOps; ++i) {
        const std::uint64_t v = 50 + ((i * 2654435761ULL) & 0x3FFFULL);
        hist.record(v);
    }
    const auto s = hist.summary();
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-052 HdrHistogram: " << kOps << " records in " << elapsed_ms
              << " ms (p50=" << s.p50 << " p99=" << s.p99 << " buckets=" << hist.bucket_count()
              << ")\n";
}

}  // namespace archdesign::test
