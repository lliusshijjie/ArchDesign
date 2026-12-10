// bench.cpp
//
// 小基准：发布、跨 ledger 读、offload、tiered 读。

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
    constexpr int kMessages = 50'000;
    Broker broker(3, ManagedConfig{1000, 3, 2});
    broker.create_topic("orders");

    const auto publish_start = Clock::now();
    for (int i = 0; i < kMessages; ++i) {
        (void)broker.publish("orders", "payload-0123456789abcdef", kEpoch + i);
    }
    const auto publish_us = elapsed_us(publish_start);
    std::cout << "== publish ==\n"
              << "  " << kMessages << " 条：" << publish_us
              << "us；ledgers=" << broker.ledger_count("orders") << "\n\n";

    const auto read_start = Clock::now();
    const auto entries = broker.read_from("orders", Position{0, 0}, 10'000);
    const auto read_us = elapsed_us(read_start);
    std::cout << "== read ==\n"
              << "  前 10000 条：" << read_us << "us，实际=" << entries.size() << "\n\n";

    const auto offload_start = Clock::now();
    const auto offloaded = broker.offload("orders");
    const auto offload_us = elapsed_us(offload_start);
    std::cout << "== offload ==\n"
              << "  ledgers=" << offloaded << "：" << offload_us
              << "us；tiered bytes=" << broker.tiered().bytes() << "\n\n";

    const auto tiered_start = Clock::now();
    const auto old = broker.read("orders", Position{0, 1});
    const auto tiered_us = elapsed_us(tiered_start);
    std::cout << "== tiered read ==\n"
              << "  (0,1)=" << (old ? old->payload : "missing") << "：" << tiered_us << "us\n";
}

}  // namespace archdesign::test
