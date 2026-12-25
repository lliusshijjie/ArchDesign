// test_support.hpp
//
// Day 37 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "runtime.hpp"
#include "select_channel.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_basic_task_poll_ready();
void test_waker_park_and_wakeup();
void test_timer_driver_ordering();
void test_coop_budget_prevents_starvation();
void test_blocking_pool_isolation();
void test_blocking_pool_bounded_concurrency();
void test_channel_recv_cancel_safe();
void test_select_cancels_loser();
void test_select_timeout_cancels_slow_op();
void test_unsafe_reader_loses_partial_data_on_cancel();
void test_cancel_safe_reader_preserves_buffer();
void test_task_set_structured_cancel();
void test_shutdown_drains_or_cancels();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
