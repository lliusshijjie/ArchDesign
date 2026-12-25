// demo.cpp
//
// 演示 HikariCP ThreadLocal 快路径、验证绕过窗口、坏连接驱逐与泄漏告警。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    PoolConfig cfg;
    cfg.min_idle = 2;
    cfg.max_size = 4;
    cfg.alive_bypass_window_ms = 500;
    cfg.leak_detection_threshold_ms = 1000;
    ConnectionPool pool(cfg, 0);

    for (int i = 0; i < 10; ++i) {
        auto c = pool.borrow(0, i * 20);
        c->close(i * 20 + 5);
    }
    const auto& m = pool.metrics();
    std::cout << "== 1. ConcurrentBag 快路径与探活绕过 ==\n"
              << "  tl_hits=" << m.tl_hits << ", validation_runs=" << m.validation_runs
              << ", validation_skipped=" << m.validation_skipped << "\n\n";

    std::cout << "== 2. 泄漏检测 ==\n";
    auto leaked = pool.borrow(3, 200);
    const auto reports = pool.housekeep(1500);
    std::cout << "  leaks detected=" << reports.size();
    if (!reports.empty()) {
        std::cout << " (conn=" << reports[0].conn_id << ", worker=" << reports[0].worker_id
                  << ", held=" << reports[0].held_ms << "ms)";
    }
    std::cout << "\n";
    leaked->close(1510);
}

}  // namespace archdesign::test
