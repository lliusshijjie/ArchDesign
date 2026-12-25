// test_registry.cpp
//
// Day 54 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"drr_equal_weights_fairness", test_drr_equal_weights_fairness},
        {"drr_weighted_proportional_share", test_drr_weighted_proportional_share},
        {"drr_variable_packet_cost", test_drr_variable_packet_cost},
        {"drr_idle_tenant_resets_deficit", test_drr_idle_tenant_resets_deficit},
        {"per_tenant_queue_isolation", test_per_tenant_queue_isolation},
        {"cgroup_cpu_quota_throttling", test_cgroup_cpu_quota_throttling},
        {"cgroup_cpu_period_replenish", test_cgroup_cpu_period_replenish},
        {"cgroup_memory_high_pressure", test_cgroup_memory_high_pressure},
        {"cgroup_memory_max_oom_isolation", test_cgroup_memory_max_oom_isolation},
        {"isolator_guaranteed_quota_fairness", test_isolator_guaranteed_quota_fairness},
        {"isolator_work_conserving_burst_borrow", test_isolator_work_conserving_burst_borrow},
        {"isolator_reclaims_burst_on_sibling_arrival",
         test_isolator_reclaims_burst_on_sibling_arrival},
        {"isolator_bulkhead_concurrency_isolation", test_isolator_bulkhead_concurrency_isolation},
        {"end_to_end", test_end_to_end},
    };
    return kCases;
}

}  // namespace archdesign::test
