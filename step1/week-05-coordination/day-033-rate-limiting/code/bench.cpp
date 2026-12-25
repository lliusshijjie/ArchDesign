// bench.cpp
//
// 基准：20 万次限流判定（TokenBucket / SlidingWindowCounter / DistributedQuotaClient）。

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
    std::cout << "== Day 33 Bench (" << kOps << " checks) ==\n";

    {
        TokenBucketLimiter tb({1'000'000.0, 1'000'000.0});
        int ok = 0;
        const auto t0 = Clock::now();
        for (int i = 0; i < kOps; ++i) ok += tb.allow(i).allowed ? 1 : 0;
        std::cout << "  TokenBucket: " << elapsed_us(t0) << "us (ok=" << ok << ")\n";
    }
    {
        SlidingWindowCounterLimiter swc(1'000'000, 1000);
        int ok = 0;
        const auto t0 = Clock::now();
        for (int i = 0; i < kOps; ++i) ok += swc.allow(i).allowed ? 1 : 0;
        std::cout << "  SlidingWinC: " << elapsed_us(t0) << "us (ok=" << ok << ")\n";
    }
    {
        CentralQuotaStore store;
        QuotaBatchConfig batch;
        batch.batch_size = 500.0;
        batch.lease_ttl_ms = 1'000'000;
        DistributedQuotaClient cli(store, "bench", {1'000'000.0, 1'000'000.0}, batch);
        int ok = 0;
        const auto t0 = Clock::now();
        for (int i = 0; i < kOps; ++i) ok += cli.allow(i).allowed ? 1 : 0;
        std::cout << "  DistBatch  : " << elapsed_us(t0) << "us (ok=" << ok
                  << ", rpcs=" << store.rpc_count() << ")\n";
    }
}

}  // namespace archdesign::test
