// test_support.hpp
//
// Day 50 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "config_client.hpp"
#include "config_server.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_publish_and_namespace_isolation();
void test_rollback_bumps_version_monotonically();
void test_long_poll_immediate_when_behind();
void test_long_poll_wakes_on_publish();
void test_long_poll_timeout_304();
void test_canary_by_instance_allowlist();
void test_canary_by_label_and_percentage();
void test_canary_promote_and_abort();
void test_client_change_listener_diff();
void test_client_rejects_invalid_config_keeps_lkg();
void test_client_outage_retains_memory_cache();
void test_client_bootstrap_from_local_disk_snapshot();
void test_client_ignores_stale_push();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
