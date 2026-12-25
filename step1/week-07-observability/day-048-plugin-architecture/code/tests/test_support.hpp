// test_support.hpp
//
// Day 48 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "builtin_filters.hpp"
#include "filter_chain.hpp"
#include "spi_registry.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_spi_register_and_instantiate();
void test_spi_version_compatibility();
void test_spi_duplicate_name_rejected();
void test_onion_execution_order();
void test_short_circuit_skips_downstream_and_backend();
void test_cache_filter_hit_and_miss();
void test_priority_sorting_overrides_registration_order();
void test_capability_sandbox_blocks_unauthorized_mutation();
void test_fuel_budget_traps_runaway_plugin();
void test_fault_isolation_fail_open();
void test_fault_isolation_fail_closed();
void test_plugin_hot_disable_and_swap();
void test_grpc_interceptor_metadata_propagation();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
