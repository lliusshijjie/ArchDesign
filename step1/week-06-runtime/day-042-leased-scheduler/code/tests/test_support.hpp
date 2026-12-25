// test_support.hpp
//
// Day 42 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "scheduler.hpp"
#include "task_store.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_submit_and_complete_basic();
void test_idempotent_submission_dedup();
void test_priority_and_capability_dispatch();
void test_worker_capacity_limit();
void test_lease_heartbeat_prevents_reclaim();
void test_worker_crash_lease_expiry_reclaims();
void test_zombie_gc_pause_blocked_by_fencing();
void test_retry_with_exponential_backoff();
void test_max_attempts_moves_to_dead_letter();
void test_non_retryable_fails_immediately();
void test_cancel_pending_and_leased();
void test_periodic_job_rearms_idempotently();
void test_coordinator_crash_and_recover();
void test_end_to_end_chaos();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
