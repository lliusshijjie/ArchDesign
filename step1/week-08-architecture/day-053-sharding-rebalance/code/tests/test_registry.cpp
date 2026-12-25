// test_registry.cpp
//
// Day 53 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"modulo_vs_consistent_hash_movement", test_modulo_vs_consistent_hash_movement},
        {"virtual_nodes_improve_balance", test_virtual_nodes_improve_balance},
        {"consistent_hash_distinct_replicas", test_consistent_hash_distinct_replicas},
        {"consistent_hash_remove_node_minimal_churn", test_consistent_hash_remove_node_minimal_churn},
        {"hash_tag_colocation", test_hash_tag_colocation},
        {"slot_balanced_assignment_and_rebalance", test_slot_balanced_assignment_and_rebalance},
        {"slot_online_migration_zero_loss", test_slot_online_migration_zero_loss},
        {"slot_migration_redirects_migrated_key", test_slot_migration_redirects_migrated_key},
        {"hotspot_detector_identifies_skew", test_hotspot_detector_identifies_skew},
        {"hot_key_salting_spreads_load", test_hot_key_salting_spreads_load},
        {"hot_key_scatter_gather_sum", test_hot_key_scatter_gather_sum},
        {"range_shard_lookup_and_split", test_range_shard_lookup_and_split},
        {"range_shard_rebalance_after_split", test_range_shard_rebalance_after_split},
        {"end_to_end", test_end_to_end},
    };
    return kCases;
}

}  // namespace archdesign::test
