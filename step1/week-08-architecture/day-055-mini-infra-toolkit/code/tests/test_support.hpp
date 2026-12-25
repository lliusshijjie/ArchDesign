// test_support.hpp
//
// Day 55 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "toolkit.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_executor_runs_concurrent_tasks();
void test_executor_bounded_queue_reject();
void test_executor_caller_runs_backpressure();
void test_executor_graceful_drain_shutdown();
void test_timer_one_shot_and_ordering();
void test_timer_cancel_prevents_execution();
void test_timer_periodic_and_cancel();
void test_config_typed_get_and_watch();
void test_config_validation_rejects_bad_update();
void test_observability_json_log_and_metrics();
void test_app_submit_records_red_metrics();
void test_app_hot_reloads_log_level();
void test_app_shutdown_drains_and_runs_lifo_hooks();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
