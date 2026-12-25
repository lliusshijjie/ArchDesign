#include "test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> cases = {
        {"borrow_and_return_basic", test_borrow_and_return_basic},
        {"thread_local_fast_path", test_thread_local_fast_path},
        {"steal_from_other_worker_cache", test_steal_from_other_worker_cache},
        {"proxy_double_close_safe", test_proxy_double_close_safe},
        {"proxy_use_after_close_rejected", test_proxy_use_after_close_rejected},
        {"max_pool_size_enforced", test_max_pool_size_enforced},
        {"direct_handoff_to_waiter", test_direct_handoff_to_waiter},
        {"validation_bypass_window", test_validation_bypass_window},
        {"broken_connection_evicted_and_replaced", test_broken_connection_evicted_and_replaced},
        {"leak_detection_reports_unreturned", test_leak_detection_reports_unreturned},
        {"idle_timeout_preserves_min_idle", test_idle_timeout_preserves_min_idle},
        {"max_lifetime_retires_gracefully", test_max_lifetime_retires_gracefully},
        {"multithreaded_contention_safety", test_multithreaded_contention_safety},
        {"end_to_end", test_end_to_end},
    };
    return cases;
}

}  // namespace archdesign::test
