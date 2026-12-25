// test_support.hpp
//
// Day 40 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "etcd_lock.hpp"
#include "fenced_storage.hpp"
#include "redis_lock.hpp"
#include "redlock.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_redis_set_nx_px_mutual_exclusion();
void test_redis_unsafe_unlock_deletes_other_owner();
void test_redis_safe_owner_checked_unlock();
void test_redis_watchdog_renewal();
void test_redlock_quorum_acquire_and_release();
void test_redlock_validity_window_expired();
void test_redlock_clock_jump_breaks_safety();
void test_gc_pause_corrupts_unfenced_storage();
void test_etcd_lease_and_keepalive();
void test_etcd_txn_monotonic_fencing_token();
void test_etcd_lease_revoke_releases_lock();
void test_fenced_storage_blocks_stale_gc_pause();
void test_fenced_storage_allows_same_owner_multiple_writes();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
