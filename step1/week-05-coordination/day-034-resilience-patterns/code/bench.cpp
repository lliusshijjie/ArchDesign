// bench.cpp
//
// 基准：20 万次 ResilientCaller 调用（正常快路径 vs 熔断快速失败路径）。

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
    constexpr int kOps = 200'000;
    std::cout << "== Day 34 Bench (" << kOps << " calls) ==\n";

    {
        RetryPolicy rp{2, 10, 100, JitterMode::None, true};
        RetryBudget budget(10.0, 0.2, 5.0);
        CircuitBreaker cb;
        Bulkhead bh(16);
        ResilientCaller caller(rp, budget, cb, bh, 50);

        int ok = 0;
        const auto t0 = Clock::now();
        for (int i = 0; i < kOps; ++i) {
            const CallResult res =
                caller.call(DeadlineContext{i + 100}, i, true,
                            [](Ms, Ms) { return CallResult{ErrorKind::Ok, "ok", 1, 0, 0}; });
            if (res.error == ErrorKind::Ok) ++ok;
        }
        std::cout << "  healthy fast-path: " << elapsed_us(t0) << "us (ok=" << ok << ")\n";
    }
    {
        RetryPolicy rp{2, 10, 100, JitterMode::None, true};
        RetryBudget budget(10.0, 0.2, 0.0);
        CircuitBreakerConfig cfg;
        cfg.min_calls = 2;
        cfg.failure_rate_threshold = 0.5;
        cfg.open_duration_ms = 1'000'000;
        CircuitBreaker cb(cfg);
        cb.record_result(false, 1, 0);
        cb.record_result(false, 1, 0);
        Bulkhead bh(16);
        ResilientCaller caller(rp, budget, cb, bh, 50);

        int rejected = 0;
        const auto t0 = Clock::now();
        for (int i = 0; i < kOps; ++i) {
            const CallResult res =
                caller.call(DeadlineContext{i + 100}, i, true,
                            [](Ms, Ms) { return CallResult{ErrorKind::Ok, "ok", 1, 0, 0}; });
            if (res.error == ErrorKind::CircuitOpen) ++rejected;
        }
        std::cout << "  open fast-fail   : " << elapsed_us(t0) << "us (rejected=" << rejected
                  << ")\n";
    }
}

}  // namespace archdesign::test
