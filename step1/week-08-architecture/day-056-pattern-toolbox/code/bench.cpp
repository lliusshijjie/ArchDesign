// bench.cpp
//
// Day 56 架构顾问蓝图推荐与 DAG 拓扑排序基准。

#include <chrono>
#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_bench() {
    PatternCatalog cat;
    PatternGraph graph(cat);
    ArchitectureAdvisor advisor(cat, graph);

    SystemConstraints c;
    c.name = "bench-platform";
    c.strong_consistency = true;
    c.high_throughput = true;
    c.multi_tenant = true;
    c.requires_retries = true;
    c.has_idempotency = true;
    c.requires_dynamic_config = true;
    c.requires_sharding = true;

    constexpr int kOps = 5000;
    const auto start = std::chrono::steady_clock::now();
    std::size_t acc = 0;
    for (int i = 0; i < kOps; ++i) {
        c.has_idempotency = (i % 2 == 0);
        acc += advisor.recommend(c).ordered_pattern_ids.size();
    }
    const auto elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "[bench] day-056 advisor: " << kOps << " blueprints in " << elapsed_ms
              << " ms (checksum=" << acc << ")\n";
}

}  // namespace archdesign::test
