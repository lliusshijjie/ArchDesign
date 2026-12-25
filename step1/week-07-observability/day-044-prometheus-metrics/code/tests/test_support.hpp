// test_support.hpp
//
// Day 44 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "metrics.hpp"
#include "registry.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_counter_monotonic_and_rate();
void test_counter_reset_handling();
void test_gauge_inc_dec_set();
void test_histogram_cumulative_buckets();
void test_histogram_quantile_p50_p95_p99();
void test_histogram_quantile_edge_cases();
void test_histogram_merge_across_instances();
void test_histogram_exemplar_attached();
void test_labels_canonical_ordering();
void test_cardinality_guard_caps_series();
void test_prometheus_text_exposition();
void test_red_metrics_helper();
void test_histogram_bucket_error_bounds();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
