// test_support.hpp
//
// Day 51 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "checker.hpp"
#include "failpoint.hpp"
#include "replicated_register.hpp"
#include "sim_engine.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_sim_deterministic_replay_identical();
void test_sim_different_seeds_explore_paths();
void test_sim_network_drop_and_dup();
void test_sim_network_reordering();
void test_sim_network_asymmetric_partition();
void test_failpoint_once_and_every_n();
void test_failpoint_crash_and_error();
void test_checker_sequential_linearizable();
void test_checker_concurrent_overlap_linearizable();
void test_checker_detects_stale_read_violation();
void test_checker_detects_value_inversion();
void test_seed_sweep_finds_buggy_replicator();
void test_failing_seed_reproduces_deterministically();
void test_fixed_replicator_passes_all_seeds();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
