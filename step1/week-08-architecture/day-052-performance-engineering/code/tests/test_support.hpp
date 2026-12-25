// test_support.hpp
//
// Day 52 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "latency_stats.hpp"
#include "load_gen.hpp"
#include "profiler.hpp"
#include "queue_model.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_latency_exact_percentiles();
void test_hdr_histogram_accuracy_bounds();
void test_coordinated_omission_hides_stall();
void test_open_loop_exposes_true_tail_latency();
void test_coordinated_omission_no_stall_matches();
void test_profiler_self_vs_inclusive_time();
void test_profiler_flamegraph_folded_export();
void test_use_method_flags_saturated_resource();
void test_use_method_healthy_resource_passes();
void test_mm1_queueing_formula_accuracy();
void test_mm1_utilization_hockey_stick();
void test_mm1_overloaded_unstable();
void test_ab_benchmark_warmup_and_speedup();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
