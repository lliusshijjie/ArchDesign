#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"basic_task_poll_ready", test_basic_task_poll_ready},
        {"waker_park_and_wakeup", test_waker_park_and_wakeup},
        {"timer_driver_ordering", test_timer_driver_ordering},
        {"coop_budget_prevents_starvation", test_coop_budget_prevents_starvation},
        {"blocking_pool_isolation", test_blocking_pool_isolation},
        {"blocking_pool_bounded_concurrency", test_blocking_pool_bounded_concurrency},
        {"channel_recv_cancel_safe", test_channel_recv_cancel_safe},
        {"select_cancels_loser", test_select_cancels_loser},
        {"select_timeout_cancels_slow_op", test_select_timeout_cancels_slow_op},
        {"unsafe_reader_loses_partial_data_on_cancel", test_unsafe_reader_loses_partial_data_on_cancel},
        {"cancel_safe_reader_preserves_buffer", test_cancel_safe_reader_preserves_buffer},
        {"task_set_structured_cancel", test_task_set_structured_cancel},
        {"shutdown_drains_or_cancels", test_shutdown_drains_or_cancels},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
