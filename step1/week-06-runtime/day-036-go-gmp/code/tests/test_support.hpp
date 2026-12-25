// test_support.hpp
//
// Day 36 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "scheduler.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_spawn_and_run_basic();
void test_runnext_lifo_locality();
void test_local_queue_overflow_to_global();
void test_global_queue_fairness_61();
void test_work_stealing_balances_load();
void test_spinning_m_cap();
void test_sysmon_preempts_cpu_hog();
void test_preempted_g_resumes_and_finishes();
void test_syscall_handoffp_keeps_p_busy();
void test_syscall_return_requeues_g();
void test_netpoller_nonblocking_io();
void test_m_count_grows_on_blocking_syscalls();
void test_metrics_track_steals_and_preemptions();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
