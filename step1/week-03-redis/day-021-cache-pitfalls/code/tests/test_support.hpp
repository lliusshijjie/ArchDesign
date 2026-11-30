// test_support.hpp
//
// Day 21 测试组共用断言与时间常量。

#pragma once

#include <string>
#include <vector>

#include "cache_aside.hpp"

namespace archdesign::test {

inline constexpr i64 kEpoch = 1'700'000'000'000LL;

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_lru_eviction();
void test_lru_ttl();
void test_bloom();
void test_cache_hit_miss();
void test_negative_cache();
void test_penetration_bloom();
void test_singleflight();
void test_stale_serve();
void test_avalanche_jitter();
void test_write_invalidate();
void test_db_failure_stale();
void test_refresh_updates();
void test_stats();
void test_capacity();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
