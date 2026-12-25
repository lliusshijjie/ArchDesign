// advisor.cpp
//
// Day 56 架构决策顾问实现。

#include "advisor.hpp"

#include <set>
#include <vector>

namespace archdesign {

ArchitectureAdvisor::ArchitectureAdvisor(const PatternCatalog& catalog, const PatternGraph& graph)
    : catalog_(catalog), graph_(graph) {}

RecommendationReport ArchitectureAdvisor::recommend(const SystemConstraints& c) const {
    RecommendationReport report;
    report.system_name = c.name;

    std::vector<std::string> selected;
    auto add = [&](const std::string& id) {
        if (catalog_.find(id) != nullptr) {
            selected.push_back(id);
        }
    };

    if (c.requires_payments_durability || c.strong_consistency) {
        add("wal");
        add("mvcc");
        add("outbox-cdc");
        add("raft-snapshot");
        add("distributed-lock");
    }
    if (c.high_throughput || c.requires_sharding) {
        add("commit-log");
        add("sharding-rebalance");
        add("perf-engineering");
    }
    if (c.high_throughput && c.requires_backpressure) {
        add("backpressure-pull");
        add("backpressure-overload");
    }
    if (c.multi_tenant && c.requires_isolation) {
        add("multi-tenant-isolation");
        add("k8s-scheduler");
    }
    if (c.requires_retries) {
        add("resilience-patterns");
        add("dlq-retry");
        if (c.has_idempotency) {
            add("delivery-semantics");
        }
    }
    if (c.requires_dynamic_config) {
        add("config-center");
    }
    if (c.requires_observability) {
        add("otel-tracing");
        add("prometheus-metrics");
        add("graceful-shutdown");
    }
    if (c.requires_deterministic_testing) {
        add("deterministic-sim");
    }

    report.ordered_pattern_ids = graph_.topological_order(selected);

    std::set<std::string> families;
    for (const auto& id : report.ordered_pattern_ids) {
        if (const auto* card = catalog_.find(id)) {
            families.insert(card->family);
        }
    }
    report.canonical_families.assign(families.begin(), families.end());

    // 显式反模式与权衡告警
    if (c.requires_retries && !c.has_idempotency) {
        report.warnings.push_back(
            "ANTI-PATTERN: retry enabled without idempotency risks duplicate side effects");
    }
    if (c.strong_consistency && c.multi_region_low_latency) {
        report.warnings.push_back(
            "TRADEOFF: strong consistency conflicts with multi-region low latency (CAP/PACELC)");
    }
    if (c.high_throughput && !c.requires_backpressure) {
        report.warnings.push_back(
            "RISK: high throughput without backpressure risks unbounded queuing and OOM");
    }
    if (c.multi_tenant && !c.requires_isolation) {
        report.warnings.push_back(
            "RISK: multi-tenant workload without isolation suffers noisy neighbor interference");
    }

    return report;
}

}  // namespace archdesign
