// demo.cpp
//
// 演示 Smooth WRR、灰故障 Outlier 摘除/恢复、局部性溢出与 P2C 躲避热点节点。

#include <iostream>
#include <map>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. Smooth Weighted Round Robin (5:1:1) ==\n  ";
    LoadBalancer swrr(LbPolicy::SmoothWeightedRR);
    const std::vector<Endpoint> w_eps = {
        {"a", "1", "z", 5, true}, {"b", "2", "z", 1, true}, {"c", "3", "z", 1, true}};
    for (int i = 0; i < 7; ++i) std::cout << swrr.pick(w_eps) << (i == 6 ? "\n\n" : " ");

    std::cout << "== 2. 灰故障 Outlier 摘除与局部性溢出 ==\n";
    ServiceRegistry reg;
    OutlierConfig ocfg;
    ocfg.consecutive_errors = 2;
    ocfg.base_ejection_ms = 1000;
    LocalityConfig lcfg;
    lcfg.local_zone = "zone-a";
    ClientRouter router(LbPolicy::RoundRobin, ocfg, lcfg);
    router.attach(reg, "orders");
    (void)reg.publish("orders", {{"a1", "10.0.0.1", "zone-a"}, {"b1", "10.0.1.1", "zone-b"}});

    router.report("a1", {false, 120.0}, 0);
    router.report("a1", {false, 120.0}, 10);
    const RouteDecision d1 = router.pick(20);
    const RouteDecision d2 = router.pick(1020);
    std::cout << "  during ejection -> " << d1.endpoint_id << " (spilled=" << d1.spilled_over
              << ")\n"
              << "  after recovery  -> " << d2.endpoint_id << " (spilled=" << d2.spilled_over
              << ")\n\n";

    std::cout << "== 3. P2C 躲避高负载节点 ==\n";
    LoadBalancer p2c(LbPolicy::PowerOfTwoChoices, 11);
    const std::vector<Endpoint> p_eps = {{"n1", "1"}, {"n2", "2"}, {"hot", "3"}};
    for (int i = 0; i < 4; ++i) p2c.on_start("hot");
    std::map<std::string, int> counts;
    for (int i = 0; i < 100; ++i) ++counts[p2c.pick(p_eps)];
    std::cout << "  n1=" << counts["n1"] << ", n2=" << counts["n2"]
              << ", hot=" << counts["hot"] << "\n";
}

}  // namespace archdesign::test
