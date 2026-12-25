// test_registry.cpp
//
// Day 51 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"sim_deterministic_replay_identical", test_sim_deterministic_replay_identical},
        {"sim_different_seeds_explore_paths", test_sim_different_seeds_explore_paths},
        {"sim_network_drop_and_dup", test_sim_network_drop_and_dup},
        {"sim_network_reordering", test_sim_network_reordering},
        {"sim_network_asymmetric_partition", test_sim_network_asymmetric_partition},
        {"failpoint_once_and_every_n", test_failpoint_once_and_every_n},
        {"failpoint_crash_and_error", test_failpoint_crash_and_error},
        {"checker_sequential_linearizable", test_checker_sequential_linearizable},
        {"checker_concurrent_overlap_linearizable", test_checker_concurrent_overlap_linearizable},
        {"checker_detects_stale_read_violation", test_checker_detects_stale_read_violation},
        {"checker_detects_value_inversion", test_checker_detects_value_inversion},
        {"seed_sweep_finds_buggy_replicator", test_seed_sweep_finds_buggy_replicator},
        {"failing_seed_reproduces_deterministically",
         test_failing_seed_reproduces_deterministically},
        {"fixed_replicator_passes_all_seeds", test_fixed_replicator_passes_all_seeds},
    };
    return kCases;
}

}  // namespace archdesign::test
