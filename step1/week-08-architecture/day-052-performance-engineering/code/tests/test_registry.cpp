// test_registry.cpp
//
// Day 52 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"latency_exact_percentiles", test_latency_exact_percentiles},
        {"hdr_histogram_accuracy_bounds", test_hdr_histogram_accuracy_bounds},
        {"coordinated_omission_hides_stall", test_coordinated_omission_hides_stall},
        {"open_loop_exposes_true_tail_latency", test_open_loop_exposes_true_tail_latency},
        {"coordinated_omission_no_stall_matches", test_coordinated_omission_no_stall_matches},
        {"profiler_self_vs_inclusive_time", test_profiler_self_vs_inclusive_time},
        {"profiler_flamegraph_folded_export", test_profiler_flamegraph_folded_export},
        {"use_method_flags_saturated_resource", test_use_method_flags_saturated_resource},
        {"use_method_healthy_resource_passes", test_use_method_healthy_resource_passes},
        {"mm1_queueing_formula_accuracy", test_mm1_queueing_formula_accuracy},
        {"mm1_utilization_hockey_stick", test_mm1_utilization_hockey_stick},
        {"mm1_overloaded_unstable", test_mm1_overloaded_unstable},
        {"ab_benchmark_warmup_and_speedup", test_ab_benchmark_warmup_and_speedup},
        {"end_to_end", test_end_to_end},
    };
    return kCases;
}

}  // namespace archdesign::test
