#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"registry_versioned_watch", test_registry_versioned_watch},
        {"control_plane_cache_resilience", test_control_plane_cache_resilience},
        {"pick_first_sticky_and_failover", test_pick_first_sticky_and_failover},
        {"round_robin_distribution", test_round_robin_distribution},
        {"smooth_weighted_rr", test_smooth_weighted_rr},
        {"p2c_avoids_hot_node", test_p2c_avoids_hot_node},
        {"outlier_consecutive_ejection", test_outlier_consecutive_ejection},
        {"outlier_error_rate_ejection", test_outlier_error_rate_ejection},
        {"outlier_max_ejection_cap", test_outlier_max_ejection_cap},
        {"outlier_recovery_and_backoff", test_outlier_recovery_and_backoff},
        {"locality_prefers_local_zone", test_locality_prefers_local_zone},
        {"locality_spillover", test_locality_spillover},
        {"panic_mode_fallback", test_panic_mode_fallback},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
