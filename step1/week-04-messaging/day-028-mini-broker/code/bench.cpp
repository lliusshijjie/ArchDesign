// bench.cpp
//
// 小基准：produce、fetch、ack、重建索引。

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
    constexpr int kMessages = 100'000;
    Broker broker(1, PartitionConfig{64 * 1024, 4096, 0});

    const auto produce_start = Clock::now();
    for (int i = 0; i < kMessages; ++i) {
        (void)broker.produce("orders", "key-" + std::to_string(i % 1000),
                             "payload-0123456789abcdef", kEpoch + i);
    }
    const auto produce_us = elapsed_us(produce_start);
    std::cout << "== produce ==\n"
              << "  " << kMessages << " 条：" << produce_us
              << "us；segments=" << broker.log("orders", 0).segment_count() << "\n\n";

    const auto fetch_start = Clock::now();
    const auto records = broker.fetch("orders", "g", 0, kMessages);
    const auto fetch_us = elapsed_us(fetch_start);
    std::cout << "== fetch ==\n"
              << "  " << records.size() << " 条：" << fetch_us
              << "us；committed=" << broker.committed("orders", "g", 0) << "\n\n";

    const auto ack_start = Clock::now();
    (void)broker.ack("orders", "g", 0, records.back().offset);
    const auto ack_us = elapsed_us(ack_start);
    std::cout << "== ack ==\n"
              << "  committed=" << broker.committed("orders", "g", 0) << "：" << ack_us
              << "us；pending=" << broker.pending("orders", "g", 0) << "\n";
}

}  // namespace archdesign::test
