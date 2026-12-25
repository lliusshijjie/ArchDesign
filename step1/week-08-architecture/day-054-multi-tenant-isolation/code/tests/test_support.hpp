// test_support.hpp
//
// Day 54 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "fair_queue.hpp"
#include "resource_cgroup.hpp"
#include "tenant_isolator.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_drr_equal_weights_fairness();
void test_drr_weighted_proportional_share();
void test_drr_variable_packet_cost();
void test_drr_idle_tenant_resets_deficit();
void test_per_tenant_queue_isolation();
void test_cgroup_cpu_quota_throttling();
void test_cgroup_cpu_period_replenish();
void test_cgroup_memory_high_pressure();
void test_cgroup_memory_max_oom_isolation();
void test_isolator_guaranteed_quota_fairness();
void test_isolator_work_conserving_burst_borrow();
void test_isolator_reclaims_burst_on_sibling_arrival();
void test_isolator_bulkhead_concurrency_isolation();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
