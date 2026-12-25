#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"basic_routing_and_metrics", test_basic_routing_and_metrics},
        {"config_epoch_fencing", test_config_epoch_fencing},
        {"tenant_rate_limiting", test_tenant_rate_limiting},
        {"single_node_grey_failure_healed", test_single_node_grey_failure_healed},
        {"idempotent_payment_no_double_charge", test_idempotent_payment_no_double_charge},
        {"non_idempotent_no_blind_retry", test_non_idempotent_no_blind_retry},
        {"deadline_short_circuits_retry", test_deadline_short_circuits_retry},
        {"bulkhead_isolates_slow_service", test_bulkhead_isolates_slow_service},
        {"circuit_breaker_trips_and_recovers", test_circuit_breaker_trips_and_recovers},
        {"retry_budget_prevents_storm", test_retry_budget_prevents_storm},
        {"fallback_static_default", test_fallback_static_default},
        {"fallback_stale_cache", test_fallback_stale_cache},
        {"fallback_fail_fast_critical", test_fallback_fail_fast_critical},
        {"end_to_end_chaos", test_end_to_end_chaos},
    };
    return cases;
}

}  // namespace archdesign::test
