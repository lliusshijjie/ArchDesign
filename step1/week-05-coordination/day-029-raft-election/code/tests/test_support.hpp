// test_support.hpp
//
// Day 29 测试组共用断言与 cluster 工具。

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

void test_initial_follower();
void test_single_node_leader();
void test_majority_election();
void test_vote_rejects_stale();
void test_log_up_to_date();
void test_heartbeat();
void test_replicate();
void test_commit();
void test_log_conflict();
void test_term_fencing();
void test_partition_minority();
void test_partition_majority();
void test_catch_up();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
