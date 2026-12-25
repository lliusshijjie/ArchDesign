// test_registry.cpp
//
// Day 50 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"publish_and_namespace_isolation", test_publish_and_namespace_isolation},
        {"rollback_bumps_version_monotonically", test_rollback_bumps_version_monotonically},
        {"long_poll_immediate_when_behind", test_long_poll_immediate_when_behind},
        {"long_poll_wakes_on_publish", test_long_poll_wakes_on_publish},
        {"long_poll_timeout_304", test_long_poll_timeout_304},
        {"canary_by_instance_allowlist", test_canary_by_instance_allowlist},
        {"canary_by_label_and_percentage", test_canary_by_label_and_percentage},
        {"canary_promote_and_abort", test_canary_promote_and_abort},
        {"client_change_listener_diff", test_client_change_listener_diff},
        {"client_rejects_invalid_config_keeps_lkg", test_client_rejects_invalid_config_keeps_lkg},
        {"client_outage_retains_memory_cache", test_client_outage_retains_memory_cache},
        {"client_bootstrap_from_local_disk_snapshot", test_client_bootstrap_from_local_disk_snapshot},
        {"client_ignores_stale_push", test_client_ignores_stale_push},
        {"end_to_end", test_end_to_end},
    };
    return kCases;
}

}  // namespace archdesign::test
