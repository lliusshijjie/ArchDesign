// demo.cpp
//
// Day 56 架构模式工具箱演示。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    std::cout << "[catalog] cards=" << cat.size()
              << " families=" << cat.canonical_families().size()
              << " dag=" << (graph.is_acyclic() ? "valid" : "cycle") << "\n";

    SystemConstraints c;
    c.name = "global-payment-saas";
    c.strong_consistency = true;
    c.multi_region_low_latency = true;
    c.high_throughput = true;
    c.multi_tenant = true;
    c.requires_retries = true;
    c.has_idempotency = false;
    c.requires_dynamic_config = true;

    auto rep = advisor.recommend(c);
    std::cout << "[blueprint] " << rep.system_name << ": " << rep.ordered_pattern_ids.size()
              << " patterns -> " << rep.canonical_families.size() << " canonical families\n";
    for (const auto& w : rep.warnings) {
        std::cout << "  [warn] " << w << "\n";
    }
}

}  // namespace archdesign::test
