// test_support.hpp
//
// Day 33 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "distributed_quota.hpp"
#include "limiters.hpp"
#include "quota_store.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_fixed_window_boundary_spike();
void test_sliding_window_log_exact();
void test_sliding_window_counter_smooth();
void test_token_bucket_burst_and_refill();
void test_token_bucket_weighted_cost();
void test_leaky_bucket_smoothing();
void test_central_store_atomic_lua();
void test_distributed_batch_amortizes_rpc();
void test_distributed_lease_expiry();
void test_distributed_partial_batch();
void test_fail_open_vs_fail_closed();
void test_tenant_isolation_fairness();
void test_global_cap_enforcement();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
