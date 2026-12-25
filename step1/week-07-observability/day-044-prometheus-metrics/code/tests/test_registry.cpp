#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"counter_monotonic_and_rate", test_counter_monotonic_and_rate},
        {"counter_reset_handling", test_counter_reset_handling},
        {"gauge_inc_dec_set", test_gauge_inc_dec_set},
        {"histogram_cumulative_buckets", test_histogram_cumulative_buckets},
        {"histogram_quantile_p50_p95_p99", test_histogram_quantile_p50_p95_p99},
        {"histogram_quantile_edge_cases", test_histogram_quantile_edge_cases},
        {"histogram_merge_across_instances", test_histogram_merge_across_instances},
        {"histogram_exemplar_attached", test_histogram_exemplar_attached},
        {"labels_canonical_ordering", test_labels_canonical_ordering},
        {"cardinality_guard_caps_series", test_cardinality_guard_caps_series},
        {"prometheus_text_exposition", test_prometheus_text_exposition},
        {"red_metrics_helper", test_red_metrics_helper},
        {"histogram_bucket_error_bounds", test_histogram_bucket_error_bounds},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
