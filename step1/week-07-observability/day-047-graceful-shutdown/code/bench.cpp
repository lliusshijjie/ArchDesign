// bench.cpp
//
// 基准：5000 次完整连接开闭 + 请求完成 + 优雅关闭。

#include <chrono>
#include <cstddef>
#include <iostream>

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
    constexpr int kReqs = 5'000;
    ShutdownCoordinator sc({0, 1000});
    sc.mark_ready();
    const ConnId c = sc.open_connection(true);

    const auto t0 = Clock::now();
    for (int i = 0; i < kReqs; ++i) {
        const AcceptResult ar = sc.accept_request(c, i);
        (void)sc.complete_request(ar.req_id, i);
    }
    sc.begin_shutdown(kReqs);
    const auto us = elapsed_us(t0);

    std::cout << "== Day 47 Bench ==\n"
              << "  " << kReqs << " accept+complete + drain: " << us
              << "us (completed=" << sc.metrics().completed_requests << ")\n";
}

}  // namespace archdesign::test
