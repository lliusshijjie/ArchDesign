// test_support.hpp
//
// Day 43 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "json_formatter.hpp"
#include "log_context.hpp"
#include "logger.hpp"
#include "redactor.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_json_basic_types();
void test_json_escapes_log_injection();
void test_level_filtering();
void test_context_raii_scope_and_override();
void test_context_snapshot_async_propagation();
void test_redactor_sensitive_keys();
void test_redactor_email_and_phone_patterns();
void test_redactor_card_and_truncation();
void test_sampler_burst_and_thereafter();
void test_sampler_window_reset();
void test_sampler_per_key_isolation();
void test_sampler_never_drops_errors();
void test_metrics_accuracy();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
