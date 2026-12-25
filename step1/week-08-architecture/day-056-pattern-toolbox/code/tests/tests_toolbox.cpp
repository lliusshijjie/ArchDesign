// tests_toolbox.cpp
//
// Day 56 架构模式工具箱 14 项单元测试。

#include <algorithm>
#include <set>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {

bool contains(const std::vector<std::string>& v, const std::string& target) {
    return std::find(v.begin(), v.end(), target) != v.end();
}

std::size_t pos_of(const std::vector<std::string>& v, const std::string& target) {
    auto it = std::find(v.begin(), v.end(), target);
    return static_cast<std::size_t>(std::distance(v.begin(), it));
}

bool has_warning_substr(const RecommendationReport& r, const std::string& sub) {
    for (const auto& w : r.warnings) {
        if (w.find(sub) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

void test_catalog_contains_all_48_core_cards() {
    PatternCatalog cat;
    check(cat.size() == 48, "catalog must contain exactly 48 core cards");
    for (int w = 1; w <= 8; ++w) {
        check(cat.search_by_week(w).size() == 6,
              "week " + std::to_string(w) + " must contain 6 core cards");
    }
}

void test_catalog_unique_ids_and_nonempty_fields() {
    PatternCatalog cat;
    std::set<std::string> ids;
    for (const auto& c : cat.all()) {
        check(ids.insert(c.id).second, "duplicate card id: " + c.id);
        check(!c.name.empty() && !c.family.empty() && !c.summary.empty(),
              "card metadata non-empty: " + c.id);
        check(!c.tags.empty(), "card has tags: " + c.id);
    }
}

void test_catalog_search_by_tag_and_category() {
    PatternCatalog cat;
    auto cons = cat.search_by_tag("consistency");
    check(cons.size() >= 4, "tag query returns consistency patterns");

    auto obs = cat.search_by_category(Category::Observability);
    check(obs.size() == 6, "observability category has 6 week-7 cards");
}

void test_catalog_canonical_families_merge() {
    PatternCatalog cat;
    auto families = cat.canonical_families();
    check(families.count("durability") > 0 && families.at("durability").size() >= 3,
          "durability family merges wal, commit-log, rdb-aof, outbox-cdc");
    check(families.count("flow-control") > 0 && families.at("flow-control").size() >= 4,
          "flow-control family merges backpressure, limiter, pool, overload");
    check(families.size() < cat.size(), "canonical families compress 48 cards");
}

void test_graph_is_dag_acyclic() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    check(graph.has_valid_edges(), "all depends_on targets exist in catalog");
    check(graph.is_acyclic(), "pattern dependency graph is a valid DAG");
}

void test_graph_transitive_prerequisites() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    auto prereqs = graph.prerequisites_of("mini-infra-toolkit");
    check(contains(prereqs, "config-center"), "direct dep config-center");
    check(contains(prereqs, "raft-core"), "transitive dep raft-core");
    check(contains(prereqs, "wal"), "root transitive dep wal");
    check(contains(prereqs, "structured-logging"), "transitive dep structured-logging");
}

void test_graph_topological_adoption_order() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    auto order = graph.topological_order({"config-center", "otel-tracing"});
    check(pos_of(order, "wal") < pos_of(order, "raft-core"), "wal before raft-core");
    check(pos_of(order, "raft-core") < pos_of(order, "config-center"),
          "raft-core before config-center");
    check(pos_of(order, "structured-logging") < pos_of(order, "otel-tracing"),
          "structured-logging before otel-tracing");
}

void test_advisor_payment_system_blueprint() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "payment-core";
    c.strong_consistency = true;
    c.requires_payments_durability = true;
    c.requires_retries = true;
    c.has_idempotency = true;
    c.requires_deterministic_testing = true;

    auto rep = advisor.recommend(c);
    check(contains(rep.ordered_pattern_ids, "outbox-cdc"), "includes outbox");
    check(contains(rep.ordered_pattern_ids, "delivery-semantics"), "includes idempotency");
    check(contains(rep.ordered_pattern_ids, "deterministic-sim"), "includes sim testing");
    check(rep.warnings.empty(), "well-formed payment constraints have no warnings");
}

void test_advisor_high_throughput_ingest_blueprint() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "telemetry-ingest";
    c.high_throughput = true;
    c.requires_sharding = true;
    c.requires_backpressure = true;

    auto rep = advisor.recommend(c);
    check(contains(rep.ordered_pattern_ids, "commit-log"), "includes commit-log");
    check(contains(rep.ordered_pattern_ids, "sharding-rebalance"), "includes sharding");
    check(contains(rep.ordered_pattern_ids, "backpressure-overload"), "includes overload guard");
}

void test_advisor_multi_tenant_saas_blueprint() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "saas-api";
    c.multi_tenant = true;
    c.requires_isolation = true;
    c.requires_dynamic_config = true;

    auto rep = advisor.recommend(c);
    check(contains(rep.ordered_pattern_ids, "multi-tenant-isolation"), "includes isolation");
    check(contains(rep.ordered_pattern_ids, "config-center"), "includes config center");
    check(pos_of(rep.ordered_pattern_ids, "rate-limiting") <
              pos_of(rep.ordered_pattern_ids, "multi-tenant-isolation"),
          "rate-limiting adopted before multi-tenant-isolation");
}

void test_advisor_flags_retry_without_idempotency_warning() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "unsafe-retry";
    c.requires_retries = true;
    c.has_idempotency = false;

    auto rep = advisor.recommend(c);
    check(has_warning_substr(rep, "idempotency"), "warns about retry without idempotency");
}

void test_advisor_flags_consistency_vs_latency_tradeoff() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "global-ledger";
    c.strong_consistency = true;
    c.multi_region_low_latency = true;

    auto rep = advisor.recommend(c);
    check(has_warning_substr(rep, "CAP/PACELC"), "warns about consistency vs latency tradeoff");
}

void test_advisor_deduplicates_family_overlap() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "full-platform";
    c.strong_consistency = true;
    c.high_throughput = true;
    c.multi_tenant = true;
    c.requires_observability = true;

    auto rep = advisor.recommend(c);
    std::set<std::string> uniq(rep.canonical_families.begin(), rep.canonical_families.end());
    check(uniq.size() == rep.canonical_families.size(), "canonical families are unique");
    check(rep.canonical_families.size() < rep.ordered_pattern_ids.size(),
          "families deduplicate overlapping patterns");
}

void test_end_to_end() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "capstone-platform";
    c.strong_consistency = true;
    c.high_throughput = true;
    c.multi_tenant = true;
    c.requires_retries = true;
    c.has_idempotency = true;
    c.requires_dynamic_config = true;
    c.requires_deterministic_testing = true;
    c.requires_sharding = true;

    auto rep = advisor.recommend(c);
    check(rep.ordered_pattern_ids.size() >= 18, "rich blueprint generated");
    check(rep.warnings.empty(), "zero warnings for clean constraints");
    // 校验输出的每一条边都严格满足拓扑顺序。
    for (const auto& id : rep.ordered_pattern_ids) {
        const std::size_t my_pos = pos_of(rep.ordered_pattern_ids, id);
        for (const auto& dep : cat.find(id)->depends_on) {
            check(pos_of(rep.ordered_pattern_ids, dep) < my_pos,
                  "dependency " + dep + " precedes " + id);
        }
    }
}

}  // namespace archdesign::test
