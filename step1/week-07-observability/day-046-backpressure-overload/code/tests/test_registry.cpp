#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"reactive_demand_bounds_delivery", test_reactive_demand_bounds_delivery},
        {"reactive_incremental_demand_and_complete", test_reactive_incremental_demand_and_complete},
        {"bounded_queue_drop_tail", test_bounded_queue_drop_tail},
        {"bounded_queue_drop_head", test_bounded_queue_drop_head},
        {"priority_shedding_protects_critical", test_priority_shedding_protects_critical},
        {"deadline_expiry_sheds_doomed_work", test_deadline_expiry_sheds_doomed_work},
        {"codel_passes_transient_burst", test_codel_passes_transient_burst},
        {"codel_sheds_standing_queue", test_codel_sheds_standing_queue},
        {"vegas_increases_limit_when_healthy", test_vegas_increases_limit_when_healthy},
        {"vegas_decreases_limit_on_queueing", test_vegas_decreases_limit_on_queueing},
        {"gradient_limiter_tracks_rtt_ratio", test_gradient_limiter_tracks_rtt_ratio},
        {"limiter_rejects_above_concurrency", test_limiter_rejects_above_concurrency},
        {"littles_law_overload_protection", test_littles_law_overload_protection},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
