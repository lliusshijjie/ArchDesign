#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"filter_resources_fit", test_filter_resources_fit},
        {"filter_node_selector", test_filter_node_selector},
        {"filter_taint_toleration", test_filter_taint_toleration},
        {"filter_pod_anti_affinity", test_filter_pod_anti_affinity},
        {"score_least_allocated", test_score_least_allocated},
        {"score_balanced_allocation", test_score_balanced_allocation},
        {"score_bin_packing_vs_spread", test_score_bin_packing_vs_spread},
        {"priority_queue_ordering", test_priority_queue_ordering},
        {"assume_pod_optimistic_cache", test_assume_pod_optimistic_cache},
        {"optimistic_bind_conflict_rollback", test_optimistic_bind_conflict_rollback},
        {"preemption_evicts_lowest_priority", test_preemption_evicts_lowest_priority},
        {"preemption_respects_equal_priority", test_preemption_respects_equal_priority},
        {"unschedulable_wakes_on_cluster_event", test_unschedulable_wakes_on_cluster_event},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
