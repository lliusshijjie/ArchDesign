// test_support.hpp
//
// Day 38 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "scheduler.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_filter_resources_fit();
void test_filter_node_selector();
void test_filter_taint_toleration();
void test_filter_pod_anti_affinity();
void test_score_least_allocated();
void test_score_balanced_allocation();
void test_score_bin_packing_vs_spread();
void test_priority_queue_ordering();
void test_assume_pod_optimistic_cache();
void test_optimistic_bind_conflict_rollback();
void test_preemption_evicts_lowest_priority();
void test_preemption_respects_equal_priority();
void test_unschedulable_wakes_on_cluster_event();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
