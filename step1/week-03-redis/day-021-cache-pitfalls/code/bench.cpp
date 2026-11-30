// bench.cpp
//
// 小基准：缓存命中吞吐、回源吞吐、Bloom 预热后的穿透拦截。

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
    Database db;
    db.set("hot", "value");
    for (int i = 0; i < 10'000; ++i) db.set("k" + std::to_string(i), "v");
    CacheConfig config;
    config.use_bloom = true;
    config.capacity = 20'000;
    CacheAside cache(db, config);

    (void)cache.get("hot", kEpoch);
    const auto hit_start = Clock::now();
    for (int i = 0; i < 1'000'000; ++i) (void)cache.get("hot", kEpoch + 1);
    const auto hit_us = elapsed_us(hit_start);
    std::cout << "== 命中 ==\n"
              << "  1,000,000 次 GET：" << hit_us << "us；DB gets=" << db.gets()
              << "；hits=" << cache.stats().hits << "\n\n";

    const auto miss_start = Clock::now();
    for (int i = 0; i < 10'000; ++i) (void)cache.get("k" + std::to_string(i), kEpoch + 1);
    const auto miss_us = elapsed_us(miss_start);
    std::cout << "== 回源 ==\n"
              << "  10,000 个 cold key：" << miss_us << "us；db_loads="
              << cache.stats().db_loads << "\n\n";

    Database empty;
    CacheConfig guard;
    guard.use_bloom = true;
    CacheAside protected_cache(empty, guard);
    const auto guard_start = Clock::now();
    for (int i = 0; i < 100'000; ++i) {
        (void)protected_cache.get("absent-" + std::to_string(i), kEpoch);
    }
    const auto guard_us = elapsed_us(guard_start);
    std::cout << "== 穿透护栏 ==\n"
              << "  100,000 个不存在的 key：" << guard_us << "us；DB gets=" << empty.gets()
              << "；拦截=" << protected_cache.stats().penetration_prevented << "\n";
}

}  // namespace archdesign::test
