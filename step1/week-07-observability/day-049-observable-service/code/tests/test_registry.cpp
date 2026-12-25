#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"basic_request_and_correlation", test_basic_request_and_correlation},
        {"w3c_traceparent_propagation", test_w3c_traceparent_propagation},
        {"structured_log_redacts_pii", test_structured_log_redacts_pii},
        {"prometheus_red_metrics_and_scrape", test_prometheus_red_metrics_and_scrape},
        {"tail_sampling_keeps_errors_and_slow", test_tail_sampling_keeps_errors_and_slow},
        {"plugin_chain_auth_short_circuit", test_plugin_chain_auth_short_circuit},
        {"plugin_fault_isolation_fail_open_and_closed", test_plugin_fault_isolation_fail_open_and_closed},
        {"adaptive_overload_sheds_low_priority", test_adaptive_overload_sheds_low_priority},
        {"adaptive_limit_shrinks_on_high_latency", test_adaptive_limit_shrinks_on_high_latency},
        {"shutdown_probes_and_prestop", test_shutdown_probes_and_prestop},
        {"shutdown_draining_rejects_and_completes", test_shutdown_draining_rejects_and_completes},
        {"shutdown_deadline_aborts_and_runs_lifo_hooks", test_shutdown_deadline_aborts_and_runs_lifo_hooks},
        {"cardinality_safe_route_metrics", test_cardinality_safe_route_metrics},
        {"end_to_end_chaos", test_end_to_end_chaos},
    };
    return cases;
}

}  // namespace archdesign::test
