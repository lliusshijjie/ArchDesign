// test_support.hpp
//
// Day 31 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "zab_cluster.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_zxid_encoding();
void test_zab_leader_election();
void test_zab_atomic_broadcast();
void test_zab_epoch_fencing();
void test_zab_recovery_trunc_diff();
void test_znode_crud_and_cas();
void test_sequential_nodes();
void test_ephemeral_no_children();
void test_session_heartbeat_and_expire();
void test_watch_data_one_shot();
void test_watch_exists_create_delete();
void test_watch_children_changed();
void test_leader_election_recipe();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
