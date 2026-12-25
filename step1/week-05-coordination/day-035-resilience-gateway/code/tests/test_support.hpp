// test_support.hpp
//
// Day 35 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "gateway.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_basic_routing_and_metrics();
void test_config_epoch_fencing();
void test_tenant_rate_limiting();
void test_single_node_grey_failure_healed();
void test_idempotent_payment_no_double_charge();
void test_non_idempotent_no_blind_retry();
void test_deadline_short_circuits_retry();
void test_bulkhead_isolates_slow_service();
void test_circuit_breaker_trips_and_recovers();
void test_retry_budget_prevents_storm();
void test_fallback_static_default();
void test_fallback_stale_cache();
void test_fallback_fail_fast_critical();
void test_end_to_end_chaos();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
