// test_support.hpp
//
// Day 45 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "collector.hpp"
#include "tracer.hpp"
#include "w3c_context.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_w3c_parse_valid_traceparent();
void test_w3c_reject_invalid_traceparent();
void test_w3c_inject_extract_roundtrip();
void test_root_and_child_span_lineage();
void test_multi_service_rpc_propagation();
void test_span_attributes_and_events();
void test_head_sampler_ratio_deterministic();
void test_head_sampler_parent_based();
void test_tail_sampler_keeps_error_trace();
void test_tail_sampler_keeps_slow_trace();
void test_tail_sampler_decision_wait_window();
void test_collector_memory_cap_evicts_oldest();
void test_trace_tree_reconstruction_and_orphans();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
