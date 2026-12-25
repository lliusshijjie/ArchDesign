// test_support.hpp
//
// Day 41 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "connection_pool.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_borrow_and_return_basic();
void test_thread_local_fast_path();
void test_steal_from_other_worker_cache();
void test_proxy_double_close_safe();
void test_proxy_use_after_close_rejected();
void test_max_pool_size_enforced();
void test_direct_handoff_to_waiter();
void test_validation_bypass_window();
void test_broken_connection_evicted_and_replaced();
void test_leak_detection_reports_unreturned();
void test_idle_timeout_preserves_min_idle();
void test_max_lifetime_retires_gracefully();
void test_multithreaded_contention_safety();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
