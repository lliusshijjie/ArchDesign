// demo.cpp
//
// 演示 Counter reset 处理、Histogram 分位数/Exemplar 与基数爆炸保护。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    MetricsRegistry reg(3);
    RedMetrics red(reg, "api", {10, 50, 100, 250});
    for (int i = 1; i <= 100; ++i) {
        red.record_request("/pay", i % 25 == 0, static_cast<double>(i),
                           i == 99 ? std::optional<Exemplar>(Exemplar{"trace-p99", 99, 1000})
                                   : std::nullopt);
    }
    std::cout << "== 1. Prometheus 文本暴露 ==\n" << reg.scrape() << "\n";

    std::cout << "== 2. 基数保护（max_series=3，写入 10 个高基数 user_id） ==\n";
    for (int i = 0; i < 10; ++i) {
        reg.counter("user_hits", "hits", {{"user_id", std::to_string(i)}}).inc();
    }
    std::cout << "  series_count=" << reg.series_count("user_hits")
              << ", overflows=" << reg.cardinality_overflows() << "\n";
}

}  // namespace archdesign::test
