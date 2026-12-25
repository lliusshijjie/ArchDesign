// bench.cpp
//
// 基准：5 万次异步任务轮询与定时器唤醒。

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
    constexpr int kTasks = 25'000;
    AsyncRuntime rt(8, 2);

    const auto t0 = Clock::now();
    for (int i = 0; i < kTasks; ++i) {
        bool armed = false;
        (void)rt.spawn("t", [armed](PollContext& ctx) mutable {
            if (!armed) {
                armed = true;
                ctx.rt.sleep_until(ctx.self, 10);
                return PollStatus::Pending;
            }
            return PollStatus::Ready;
        });
    }
    (void)rt.run_until_idle(kTasks * 2);
    rt.advance_time(10);
    (void)rt.run_until_idle(kTasks * 2);
    const auto us = elapsed_us(t0);

    std::cout << "== Day 37 Bench ==\n"
              << "  " << kTasks << " sleep-wake tasks (" << rt.metrics().polls
              << " polls): " << us << "us\n"
              << "  timers_fired=" << rt.metrics().timers_fired
              << ", completed=" << rt.metrics().completed << "\n";
}

}  // namespace archdesign::test
