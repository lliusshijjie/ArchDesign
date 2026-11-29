// bench.cpp
//
// 小基准：XADD 吞吐、group 消费、PEL 扫描/认领。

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
    constexpr int kEntries = 100'000;
    Broker broker;

    const auto add_start = Clock::now();
    for (int i = 0; i < kEntries; ++i) {
        broker.xadd(fields({{"i", std::to_string(i)}, {"payload", "0123456789abcdef"}}),
                    std::nullopt, 0, kEpoch + i / 1000);
    }
    const auto add_us = elapsed_us(add_start);
    std::cout << "== XADD ==\n"
              << "  " << kEntries << " 条：" << add_us << "us；stream=" << broker.stream().size()
              << "；last_id=" << id_to_string(broker.stream().last_id()) << "\n\n";

    broker.create_group("g", Id{0, 0});
    const auto read_start = Clock::now();
    const auto entries = broker.xreadgroup("g", "c1", kEntries, kEpoch + 100, false);
    const auto read_us = elapsed_us(read_start);
    std::cout << "== XREADGROUP ==\n"
              << "  读到 " << entries.size() << " 条：" << read_us
              << "us；PEL=" << broker.xpending("g").count << "\n\n";

    const auto claim_start = Clock::now();
    const ClaimResult claimed = broker.xautoclaim("g", "c2", 0, Id{0, 0}, kEntries,
                                                 kEpoch + 200, true);
    const auto claim_us = elapsed_us(claim_start);
    std::cout << "== XAUTOCLAIM ==\n"
              << "  claimed=" << claimed.claimed.size() << "：" << claim_us
              << "us；PEL=" << broker.xpending("g").count << "\n";
}

}  // namespace archdesign::test
