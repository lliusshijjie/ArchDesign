// demo.cpp
//
// Day 52 性能工程演示：协调省略对比、M/M/1 曲线与折叠火焰图。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ServerModel model{2.0, 1000.0, 500.0};
    auto closed = compute_exact_summary(run_closed_loop(model, 10.0, 3000.0));
    auto open = compute_exact_summary(run_open_loop(model, 10.0, 3000.0));
    std::cout << "[closed-loop] n=" << closed.count << " p50=" << closed.p50
              << "ms p95=" << closed.p95 << "ms p99=" << closed.p99 << "ms\n";
    std::cout << "[open-loop]   n=" << open.count << " p50=" << open.p50
              << "ms p95=" << open.p95 << "ms p99=" << open.p99 << "ms\n";

    auto m50 = analyze_mm1(50.0, 100.0);
    auto m95 = analyze_mm1(95.0, 100.0);
    std::cout << "[M/M/1] rho=0.50 W=" << m50.avg_response << "s | rho=0.95 W=" << m95.avg_response
              << "s\n";

    SampleProfiler prof;
    prof.record_stack({"main", "serve", "parse_json"}, 25);
    prof.record_stack({"main", "serve", "db_query"}, 65);
    prof.record_stack({"main", "gc"}, 10);
    std::cout << "[folded]\n" << prof.export_folded_stacks();
}

}  // namespace archdesign::test
