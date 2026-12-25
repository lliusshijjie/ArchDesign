#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"fixed_window_boundary_spike", test_fixed_window_boundary_spike},
        {"sliding_window_log_exact", test_sliding_window_log_exact},
        {"sliding_window_counter_smooth", test_sliding_window_counter_smooth},
        {"token_bucket_burst_and_refill", test_token_bucket_burst_and_refill},
        {"token_bucket_weighted_cost", test_token_bucket_weighted_cost},
        {"leaky_bucket_smoothing", test_leaky_bucket_smoothing},
        {"central_store_atomic_lua", test_central_store_atomic_lua},
        {"distributed_batch_amortizes_rpc", test_distributed_batch_amortizes_rpc},
        {"distributed_lease_expiry", test_distributed_lease_expiry},
        {"distributed_partial_batch", test_distributed_partial_batch},
        {"fail_open_vs_fail_closed", test_fail_open_vs_fail_closed},
        {"tenant_isolation_fairness", test_tenant_isolation_fairness},
        {"global_cap_enforcement", test_global_cap_enforcement},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
