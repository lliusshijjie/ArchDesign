// test_support.hpp
//
// Day 34 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "bulkhead.hpp"
#include "circuit_breaker.hpp"
#include "resilient_caller.hpp"
#include "retry_policy.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_deadline_propagation_chain();
void test_deadline_clamps_child_timeout();
void test_backoff_exponential_and_cap();
void test_backoff_full_jitter_spread();
void test_retry_idempotency_guard();
void test_retry_respects_deadline();
void test_retry_budget_caps_storm();
void test_cb_closed_to_open();
void test_cb_slow_call_trips();
void test_cb_open_fast_fail_and_half_open();
void test_cb_half_open_recover_and_reopen();
void test_bulkhead_isolation();
void test_retry_storm_comparison();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
