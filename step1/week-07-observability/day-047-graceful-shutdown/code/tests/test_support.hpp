// test_support.hpp
//
// Day 47 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "shutdown_coordinator.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_probes_starting_to_running();
void test_sigterm_flips_readiness_keeps_liveness();
void test_prestop_accepts_stale_routed_traffic();
void test_draining_rejects_new_connections();
void test_idle_keepalive_closed_immediately();
void test_active_keepalive_closes_after_response();
void test_fast_exit_when_drained_early();
void test_deadline_cancels_stragglers();
void test_cleanup_hooks_run_lifo();
void test_cleanup_hook_failure_continues();
void test_idempotent_repeated_sigterm();
void test_prestop_zero_skips_directly_to_draining();
void test_metrics_track_drained_and_aborted();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
