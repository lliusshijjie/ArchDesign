// test_registry.cpp
//
// Day 55 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"executor_runs_concurrent_tasks", test_executor_runs_concurrent_tasks},
        {"executor_bounded_queue_reject", test_executor_bounded_queue_reject},
        {"executor_caller_runs_backpressure", test_executor_caller_runs_backpressure},
        {"executor_graceful_drain_shutdown", test_executor_graceful_drain_shutdown},
        {"timer_one_shot_and_ordering", test_timer_one_shot_and_ordering},
        {"timer_cancel_prevents_execution", test_timer_cancel_prevents_execution},
        {"timer_periodic_and_cancel", test_timer_periodic_and_cancel},
        {"config_typed_get_and_watch", test_config_typed_get_and_watch},
        {"config_validation_rejects_bad_update", test_config_validation_rejects_bad_update},
        {"observability_json_log_and_metrics", test_observability_json_log_and_metrics},
        {"app_submit_records_red_metrics", test_app_submit_records_red_metrics},
        {"app_hot_reloads_log_level", test_app_hot_reloads_log_level},
        {"app_shutdown_drains_and_runs_lifo_hooks", test_app_shutdown_drains_and_runs_lifo_hooks},
        {"end_to_end", test_end_to_end},
    };
    return kCases;
}

}  // namespace archdesign::test
