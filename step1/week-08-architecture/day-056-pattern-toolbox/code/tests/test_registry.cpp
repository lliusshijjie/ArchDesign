// test_registry.cpp
//
// Day 56 测试用例注册表。

#include "tests/test_support.hpp"

namespace archdesign::test {

const std::vector<TestCase>& test_cases() {
    static const std::vector<TestCase> kCases = {
        {"catalog_contains_all_48_core_cards", test_catalog_contains_all_48_core_cards},
        {"catalog_unique_ids_and_nonempty_fields", test_catalog_unique_ids_and_nonempty_fields},
        {"catalog_search_by_tag_and_category", test_catalog_search_by_tag_and_category},
        {"catalog_canonical_families_merge", test_catalog_canonical_families_merge},
        {"graph_is_dag_acyclic", test_graph_is_dag_acyclic},
        {"graph_transitive_prerequisites", test_graph_transitive_prerequisites},
        {"graph_topological_adoption_order", test_graph_topological_adoption_order},
        {"advisor_payment_system_blueprint", test_advisor_payment_system_blueprint},
        {"advisor_high_throughput_ingest_blueprint", test_advisor_high_throughput_ingest_blueprint},
        {"advisor_multi_tenant_saas_blueprint", test_advisor_multi_tenant_saas_blueprint},
        {"advisor_flags_retry_without_idempotency_warning",
         test_advisor_flags_retry_without_idempotency_warning},
        {"advisor_flags_consistency_vs_latency_tradeoff",
         test_advisor_flags_consistency_vs_latency_tradeoff},
        {"advisor_deduplicates_family_overlap", test_advisor_deduplicates_family_overlap},
        {"end_to_end", test_end_to_end},
    };
    return kCases;
}

}  // namespace archdesign::test
