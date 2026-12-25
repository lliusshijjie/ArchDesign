// test_support.hpp
//
// Day 56 测试组共用断言与声明。

#pragma once

#include <string>
#include <vector>

#include "advisor.hpp"
#include "catalog.hpp"
#include "graph.hpp"

namespace archdesign::test {

void check(bool condition, const std::string& message);

struct TestCase {
    const char* name;
    void (*fn)();
};

void test_catalog_contains_all_48_core_cards();
void test_catalog_unique_ids_and_nonempty_fields();
void test_catalog_search_by_tag_and_category();
void test_catalog_canonical_families_merge();
void test_graph_is_dag_acyclic();
void test_graph_transitive_prerequisites();
void test_graph_topological_adoption_order();
void test_advisor_payment_system_blueprint();
void test_advisor_high_throughput_ingest_blueprint();
void test_advisor_multi_tenant_saas_blueprint();
void test_advisor_flags_retry_without_idempotency_warning();
void test_advisor_flags_consistency_vs_latency_tradeoff();
void test_advisor_deduplicates_family_overlap();
void test_end_to_end();

const std::vector<TestCase>& test_cases();

void run_demo();
void run_bench();

}  // namespace archdesign::test
