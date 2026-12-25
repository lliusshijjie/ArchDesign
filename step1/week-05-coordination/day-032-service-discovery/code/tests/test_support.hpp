// test_support.hpp
//
// Day 32 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "client_router.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_registry_versioned_watch();
void test_control_plane_cache_resilience();
void test_pick_first_sticky_and_failover();
void test_round_robin_distribution();
void test_smooth_weighted_rr();
void test_p2c_avoids_hot_node();
void test_outlier_consecutive_ejection();
void test_outlier_error_rate_ejection();
void test_outlier_max_ejection_cap();
void test_outlier_recovery_and_backoff();
void test_locality_prefers_local_zone();
void test_locality_spillover();
void test_panic_mode_fallback();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
