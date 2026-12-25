// test_support.hpp
//
// Day 30 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "cluster.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_noop_on_election();
void test_kv_apply();
void test_read_index_linearizable();
void test_read_index_rejects_partitioned();
void test_lease_read_fast_path();
void test_lease_read_expires();
void test_snapshot_compact();
void test_install_snapshot_lagging();
void test_install_snapshot_stale_ignored();
void test_learner_replication();
void test_joint_consensus_quorum();
void test_membership_expand_3_to_5();
void test_membership_shrink_leader_stepdown();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
