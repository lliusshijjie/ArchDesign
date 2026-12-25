#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"deadline_propagation_chain", test_deadline_propagation_chain},
        {"deadline_clamps_child_timeout", test_deadline_clamps_child_timeout},
        {"backoff_exponential_and_cap", test_backoff_exponential_and_cap},
        {"backoff_full_jitter_spread", test_backoff_full_jitter_spread},
        {"retry_idempotency_guard", test_retry_idempotency_guard},
        {"retry_respects_deadline", test_retry_respects_deadline},
        {"retry_budget_caps_storm", test_retry_budget_caps_storm},
        {"cb_closed_to_open", test_cb_closed_to_open},
        {"cb_slow_call_trips", test_cb_slow_call_trips},
        {"cb_open_fast_fail_and_half_open", test_cb_open_fast_fail_and_half_open},
        {"cb_half_open_recover_and_reopen", test_cb_half_open_recover_and_reopen},
        {"bulkhead_isolation", test_bulkhead_isolation},
        {"retry_storm_comparison", test_retry_storm_comparison},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
