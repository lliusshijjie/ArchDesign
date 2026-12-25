// bench.cpp
//
// 基准：10 万次 Cron 匹配与 2 万次分布式槽位抢占/完成。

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
    constexpr int kEvals = 100'000;
    constexpr int kClaims = 20'000;

    const auto expr = CronExpr::parse("*/5 9-18 * * 1-5").value();
    const EpochMin base = to_epoch_min(2026, 1, 1, 0, 0);

    const auto t0 = Clock::now();
    int hits = 0;
    for (int i = 0; i < kEvals; ++i) {
        if (expr.matches(base + i)) ++hits;
    }
    const auto eval_us = elapsed_us(t0);

    TriggerStore store;
    const auto t1 = Clock::now();
    int ok = 0;
    for (int i = 0; i < kClaims; ++i) {
        auto r = store.claim_slot("job", base + i, "n1", 5, base + i);
        if (r.has_value() && store.complete_run("job", base + i, "n1", r->fencing_token)) ++ok;
    }
    const auto claim_us = elapsed_us(t1);

    std::cout << "== Day 39 Bench ==\n"
              << "  " << kEvals << " cron matches: " << eval_us << "us (hits=" << hits << ")\n"
              << "  " << kClaims << " claim+complete: " << claim_us << "us (ok=" << ok << ")\n";
}

}  // namespace archdesign::test
