// tests_discovery.cpp
//
// 验证版本化注册表、控制面缓存容灾、LB 策略、Outlier 摘除与恢复、局部性溢出与 Panic Mode。

#include <map>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_registry_versioned_watch() {
    ServiceRegistry reg;
    ClientRouter router(LbPolicy::RoundRobin);
    router.attach(reg, "orders");

    const std::uint64_t v1 = reg.publish("orders", {{"a", "10.0.0.1:80"}});
    check(v1 == 1 && router.current_version() == 1, "received v1");
    const std::uint64_t v2 =
        reg.publish("orders", {{"a", "10.0.0.1:80"}, {"b", "10.0.0.2:80"}});
    check(v2 == 2 && router.cached_endpoint_count() == 2, "received v2");

    // 忽略旧版本快照。
    router.apply_snapshot(DiscoverySnapshot{"orders", 1, {{"stale", "0.0.0.0:1"}}});
    check(router.current_version() == 2 && router.cached_endpoint_count() == 2,
          "stale snapshot ignored");
}

void test_control_plane_cache_resilience() {
    ServiceRegistry reg;
    ClientRouter router(LbPolicy::RoundRobin);
    router.attach(reg, "payments");
    (void)reg.publish("payments", {{"p1", "10.0.1.1:80"}, {"p2", "10.0.1.2:80"}});

    reg.set_available(false);
    check(!reg.latest("payments").has_value(), "control plane unreachable");
    (void)reg.publish("payments", {{"p3", "10.0.1.3:80"}});  // 未推送
    check(router.current_version() == 1, "cache retains v1 during outage");
    check(router.pick(0).ok, "data plane continues routing from cache");
}

void test_pick_first_sticky_and_failover() {
    LoadBalancer lb(LbPolicy::PickFirst);
    std::vector<Endpoint> eps = {{"a", "1"}, {"b", "2"}, {"c", "3"}};
    check(lb.pick(eps) == "a", "pick first picks a");
    check(lb.pick(eps) == "a", "pick first stays sticky on a");

    eps.erase(eps.begin());
    check(lb.pick(eps) == "b", "failover to b when a removed");
}

void test_round_robin_distribution() {
    LoadBalancer lb(LbPolicy::RoundRobin);
    std::vector<Endpoint> eps = {{"a", "1"}, {"b", "2"}, {"c", "3"}};
    check(lb.pick(eps) == "a", "rr 1");
    check(lb.pick(eps) == "b", "rr 2");
    check(lb.pick(eps) == "c", "rr 3");
    check(lb.pick(eps) == "a", "rr wraps");
}

void test_smooth_weighted_rr() {
    LoadBalancer lb(LbPolicy::SmoothWeightedRR);
    std::vector<Endpoint> eps = {
        {"a", "1", "z", 5, true}, {"b", "2", "z", 1, true}, {"c", "3", "z", 1, true}};
    std::vector<std::string> seq;
    std::map<std::string, int> counts;
    for (int i = 0; i < 7; ++i) {
        std::string id = lb.pick(eps);
        seq.push_back(id);
        ++counts[id];
    }
    check(counts["a"] == 5 && counts["b"] == 1 && counts["c"] == 1, "exact 5:1:1 ratio");
    check(seq == std::vector<std::string>({"a", "a", "b", "a", "c", "a", "a"}),
          "smooth sequence avoids bursts");
}

void test_p2c_avoids_hot_node() {
    LoadBalancer lb(LbPolicy::PowerOfTwoChoices, 7);
    std::vector<Endpoint> eps = {{"fast", "1"}, {"slow", "2"}, {"ok", "3"}};
    for (int i = 0; i < 5; ++i) lb.on_start("slow");
    lb.on_finish("fast", 1.0);
    lb.on_finish("ok", 2.0);
    lb.on_finish("slow", 200.0);

    std::map<std::string, int> counts;
    for (int i = 0; i < 300; ++i) ++counts[lb.pick(eps)];
    check(counts["slow"] == 0, "P2C always avoids overloaded node when paired with another");
    check(counts["fast"] > 100 && counts["ok"] > 50, "traffic distributed to healthy nodes");
}

void test_outlier_consecutive_ejection() {
    OutlierConfig cfg;
    cfg.consecutive_errors = 3;
    cfg.base_ejection_ms = 1000;
    cfg.max_ejection_percent = 50;
    OutlierDetector od(cfg);

    od.record("n1", false, 0, 4);
    od.record("n1", false, 10, 4);
    check(!od.is_ejected("n1", 10), "not ejected at 2 errors");
    od.record("n1", false, 20, 4);
    check(od.is_ejected("n1", 20), "ejected at 3 consecutive errors");
    check(od.is_ejected("n1", 1019), "still ejected before deadline");
    check(!od.is_ejected("n1", 1020), "recovered at deadline");
}

void test_outlier_error_rate_ejection() {
    OutlierConfig cfg;
    cfg.consecutive_errors = 100;  // 仅靠错误率触发
    cfg.min_requests = 10;
    cfg.error_rate_threshold = 0.5;
    cfg.max_ejection_percent = 50;
    OutlierDetector od(cfg);

    for (int i = 0; i < 5; ++i) {
        od.record("n1", true, i, 4);
        od.record("n1", false, i, 4);
    }
    check(od.is_ejected("n1", 10), "50% error rate over 10 requests ejects node");
}

void test_outlier_max_ejection_cap() {
    OutlierConfig cfg;
    cfg.consecutive_errors = 1;
    cfg.max_ejection_percent = 50;
    OutlierDetector od(cfg);

    od.record("n1", false, 0, 4);
    od.record("n2", false, 0, 4);
    od.record("n3", false, 0, 4);
    od.record("n4", false, 0, 4);
    check(od.active_ejected_count(0) == 2, "max_ejection_percent caps ejection at 2/4");
}

void test_outlier_recovery_and_backoff() {
    OutlierConfig cfg;
    cfg.consecutive_errors = 2;
    cfg.base_ejection_ms = 1000;
    cfg.max_ejection_ms = 8000;
    cfg.max_ejection_percent = 100;
    OutlierDetector od(cfg);

    od.record("n1", false, 0, 2);
    od.record("n1", false, 1, 2);
    check(od.ejected_until("n1") == 1001, "1st ejection = 1000ms");

    od.record("n1", false, 1001, 2);
    od.record("n1", false, 1002, 2);
    check(od.ejected_until("n1") == 3002, "2nd ejection doubles to 2000ms");
}

void test_locality_prefers_local_zone() {
    LocalityConfig lcfg;
    lcfg.local_zone = "zone-a";
    ClientRouter router(LbPolicy::RoundRobin, {}, lcfg);
    router.apply_snapshot(DiscoverySnapshot{
        "api", 1, {{"a1", "1", "zone-a"}, {"b1", "2", "zone-b"}, {"b2", "3", "zone-b"}}});

    for (int i = 0; i < 10; ++i) {
        RouteDecision d = router.pick(0);
        check(d.ok && d.zone == "zone-a" && !d.spilled_over, "healthy local zone takes 100% traffic");
    }
}

void test_locality_spillover() {
    LocalityConfig lcfg;
    lcfg.local_zone = "zone-a";
    lcfg.overprovisioning_factor = 1.0;  // 健康比例 1/2 -> 50% 本地，50% 溢出
    ClientRouter router(LbPolicy::RoundRobin, {}, lcfg);
    router.apply_snapshot(DiscoverySnapshot{
        "api",
        1,
        {{"a1", "1", "zone-a", 1, true},
         {"a2", "2", "zone-a", 1, false},
         {"b1", "3", "zone-b", 1, true}}});

    int local = 0;
    int remote = 0;
    for (int i = 0; i < 20; ++i) {
        RouteDecision d = router.pick(0);
        if (d.spilled_over) ++remote;
        else ++local;
    }
    check(local == 10 && remote == 10, "50/50 locality spillover");
}

void test_panic_mode_fallback() {
    LocalityConfig lcfg;
    lcfg.enable_panic_mode = true;
    ClientRouter router(LbPolicy::RoundRobin, {}, lcfg);
    router.apply_snapshot(DiscoverySnapshot{
        "api", 1, {{"a1", "1", "zone-a", 1, false}, {"a2", "2", "zone-a", 1, false}}});

    RouteDecision d = router.pick(0);
    check(d.ok && d.panic_mode, "panic mode routes to cached endpoints when all unhealthy");
}

void test_end_to_end() {
    ServiceRegistry reg;
    OutlierConfig ocfg;
    ocfg.consecutive_errors = 2;
    ocfg.base_ejection_ms = 500;
    ocfg.max_ejection_percent = 50;
    LocalityConfig lcfg;
    lcfg.local_zone = "zone-a";
    lcfg.overprovisioning_factor = 1.0;

    ClientRouter router(LbPolicy::RoundRobin, ocfg, lcfg);
    router.attach(reg, "search");
    (void)reg.publish("search", {{"a1", "1", "zone-a"}, {"b1", "2", "zone-b"}});

    // a1 连续失败两次后被摘除，全部流量溢出到 zone-b。
    router.report("a1", {false, 50.0}, 10);
    router.report("a1", {false, 50.0}, 20);
    RouteDecision d1 = router.pick(30);
    check(d1.ok && d1.endpoint_id == "b1" && d1.spilled_over, "spilled over to b1");

    // 摘除期满后恢复。
    RouteDecision d2 = router.pick(600);
    check(d2.ok && d2.endpoint_id == "a1" && !d2.spilled_over, "a1 recovered");
}

}  // namespace archdesign::test
