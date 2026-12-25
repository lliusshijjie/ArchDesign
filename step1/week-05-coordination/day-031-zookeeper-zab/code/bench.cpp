// bench.cpp
//
// 基准：2 万次 ZAB 广播写（Create/SetData）与 Watch 触发吞吐。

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
    constexpr int kOps = 20'000;
    ZabCluster zk(3);
    (void)zk.elect_leader();
    const SessionId sid = zk.open_session(10'000, 0);
    (void)zk.create(sid, "/bench", "init");

    const auto start = Clock::now();
    for (int i = 0; i < kOps; ++i) {
        (void)zk.set_data("/bench", "v" + std::to_string(i));
    }
    const auto us = elapsed_us(start);
    std::cout << "== Day 31 Bench ==\n"
              << "  " << kOps << " replicated SetData: " << us << "us\n"
              << "  final version=" << zk.get_data("/bench").stat.version
              << ", last_zxid=" << zk.node(zk.leader()).committed_zxid() << "\n";
}

}  // namespace archdesign::test
