#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"w3c_parse_valid_traceparent", test_w3c_parse_valid_traceparent},
        {"w3c_reject_invalid_traceparent", test_w3c_reject_invalid_traceparent},
        {"w3c_inject_extract_roundtrip", test_w3c_inject_extract_roundtrip},
        {"root_and_child_span_lineage", test_root_and_child_span_lineage},
        {"multi_service_rpc_propagation", test_multi_service_rpc_propagation},
        {"span_attributes_and_events", test_span_attributes_and_events},
        {"head_sampler_ratio_deterministic", test_head_sampler_ratio_deterministic},
        {"head_sampler_parent_based", test_head_sampler_parent_based},
        {"tail_sampler_keeps_error_trace", test_tail_sampler_keeps_error_trace},
        {"tail_sampler_keeps_slow_trace", test_tail_sampler_keeps_slow_trace},
        {"tail_sampler_decision_wait_window", test_tail_sampler_decision_wait_window},
        {"collector_memory_cap_evicts_oldest", test_collector_memory_cap_evicts_oldest},
        {"trace_tree_reconstruction_and_orphans", test_trace_tree_reconstruction_and_orphans},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
