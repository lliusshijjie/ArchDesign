// test_support.hpp
//
// Day 49 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "service.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_basic_request_and_correlation();
void test_w3c_traceparent_propagation();
void test_structured_log_redacts_pii();
void test_prometheus_red_metrics_and_scrape();
void test_tail_sampling_keeps_errors_and_slow();
void test_plugin_chain_auth_short_circuit();
void test_plugin_fault_isolation_fail_open_and_closed();
void test_adaptive_overload_sheds_low_priority();
void test_adaptive_limit_shrinks_on_high_latency();
void test_shutdown_probes_and_prestop();
void test_shutdown_draining_rejects_and_completes();
void test_shutdown_deadline_aborts_and_runs_lifo_hooks();
void test_cardinality_safe_route_metrics();
void test_end_to_end_chaos();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
