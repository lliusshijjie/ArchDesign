// test_support.hpp
//
// Day 53 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "consistent_hash.hpp"
#include "hotspot.hpp"
#include "slot_router.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_modulo_vs_consistent_hash_movement();
void test_virtual_nodes_improve_balance();
void test_consistent_hash_distinct_replicas();
void test_consistent_hash_remove_node_minimal_churn();
void test_hash_tag_colocation();
void test_slot_balanced_assignment_and_rebalance();
void test_slot_online_migration_zero_loss();
void test_slot_migration_redirects_migrated_key();
void test_hotspot_detector_identifies_skew();
void test_hot_key_salting_spreads_load();
void test_hot_key_scatter_gather_sum();
void test_range_shard_lookup_and_split();
void test_range_shard_rebalance_after_split();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
