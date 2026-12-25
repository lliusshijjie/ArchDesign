// tests_gateway.cpp
//
// 验证韧性网关的端到端行为：版本 fencing、租户限流、灰故障摘除、幂等重试、
// deadline、舱壁隔离、熔断恢复、重试预算、分级降级与混沌场景。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {

RouteConfig make_route(const std::string& path, FallbackPolicy fallback) {
    RouteConfig cfg;
    cfg.path = path;
    cfg.fallback_policy = fallback;
    cfg.timeout_ms = 100;
    cfg.max_attempts = 2;
    cfg.base_backoff_ms = 10;
    cfg.max_concurrent = 2;
    cfg.cb_window = 6;
    cfg.cb_min_calls = 4;
    cfg.cb_fail_rate = 0.5;
    cfg.cb_open_ms = 500;
    cfg.cb_half_open_probes = 2;
    cfg.outlier_consecutive_errors = 2;
    cfg.outlier_ejection_ms = 1000;
    cfg.outlier_max_ejection_percent = 50;
    cfg.static_fallback_body = "{\"fallback\":true}";
    return cfg;
}

}  // namespace

void test_basic_routing_and_metrics() {
    ResilientGateway gw;
    gw.register_route(make_route("/pay", FallbackPolicy::FailFast), 1, {{"p1"}, {"p2"}});
    const GatewayResponse r1 = gw.handle({"t1", "/pay", "ord1", "idem1", true, 500, 0});
    const GatewayResponse r2 = gw.handle({"t1", "/pay", "ord2", "idem2", true, 500, 10});

    check(r1.status == StatusCode::Ok && r1.backend_id == "p1", "1st hits p1");
    check(r2.status == StatusCode::Ok && r2.backend_id == "p2", "2nd hits p2");
    check(gw.metrics("/pay").ok == 2 && gw.metrics("/pay").upstream_calls == 2, "metrics ok");
}

void test_config_epoch_fencing() {
    ResilientGateway gw;
    gw.register_route(make_route("/api", FallbackPolicy::FailFast), 5, {{"a1"}});
    check(!gw.update_route_backends("/api", 4, {{"stale"}}), "stale epoch rejected");
    check(!gw.update_route_backends("/api", 5, {{"dup"}}), "duplicate epoch rejected");
    check(gw.update_route_backends("/api", 6, {{"a2"}}), "newer epoch accepted");
    check(gw.route_epoch("/api") == 6, "epoch updated to 6");
    check(gw.handle({"", "/api", "k", "", true, 500, 0}).backend_id == "a2", "routes to new node");
}

void test_tenant_rate_limiting() {
    ResilientGateway gw;
    gw.register_tenant("noisy", 2.0, 0.0);
    gw.register_tenant("vip", 2.0, 0.0);
    gw.register_route(make_route("/pay", FallbackPolicy::FailFast), 1, {{"p1"}});

    check(gw.handle({"noisy", "/pay", "1", "", true, 500, 0}).status == StatusCode::Ok, "n1");
    check(gw.handle({"noisy", "/pay", "2", "", true, 500, 0}).status == StatusCode::Ok, "n2");
    check(gw.handle({"noisy", "/pay", "3", "", true, 500, 0}).status == StatusCode::RateLimited,
          "noisy rate limited");
    check(gw.handle({"vip", "/pay", "4", "", true, 500, 0}).status == StatusCode::Ok,
          "vip unaffected");
}

void test_single_node_grey_failure_healed() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/profile", FallbackPolicy::FailFast);
    cfg.cb_min_calls = 100;  // 观察 Outlier 单独摘除坏节点
    gw.register_route(cfg, 1, {{"n1"}, {"n2"}});
    gw.set_backend_fault("/profile", "n1", true);

    (void)gw.handle({"", "/profile", "k1", "", true, 500, 0});
    (void)gw.handle({"", "/profile", "k2", "", true, 500, 10});
    check(gw.is_backend_ejected("/profile", "n1", 20), "grey node n1 ejected");

    for (int i = 0; i < 5; ++i) {
        const GatewayResponse r = gw.handle({"", "/profile", "u", "", true, 500, 20 + i});
        check(r.status == StatusCode::Ok && r.backend_id == "n2", "routed exclusively to healthy n2");
    }
}

void test_idempotent_payment_no_double_charge() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/pay", FallbackPolicy::FailFast);
    cfg.max_attempts = 2;
    gw.register_route(cfg, 1, {{"p1"}, {"p2"}});
    gw.set_backend_fault("/pay", "p1", false, 0, true, 5);  // 提交后回包超时

    const GatewayResponse r = gw.handle({"t1", "/pay", "ord-99", "pay-key-99", true, 500, 0});
    check(r.status == StatusCode::Ok, "retry succeeded");
    check(r.attempts == 2, "retried on alternate backend");
    check(r.from_idempotency_cache, "2nd attempt hit idempotency ledger");
    check(gw.actual_executions("/pay") == 1, "charged exactly once despite timeout");
}

void test_non_idempotent_no_blind_retry() {
    ResilientGateway gw;
    gw.register_route(make_route("/charge", FallbackPolicy::FailFast), 1, {{"p1"}, {"p2"}});
    gw.set_backend_fault("/charge", "p1", false, 1, false, 5);

    const GatewayResponse r = gw.handle({"t1", "/charge", "ord-1", "", false, 500, 0});
    check(r.status == StatusCode::UpstreamError, "failed without blind retry");
    check(r.attempts == 1, "non-idempotent without key attempted once");
}

void test_deadline_short_circuits_retry() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/search", FallbackPolicy::FailFast);
    cfg.base_backoff_ms = 200;
    gw.register_route(cfg, 1, {{"s1"}, {"s2"}});
    gw.set_backend_fault("/search", "s1", false, 1, false, 10);

    const GatewayResponse r = gw.handle({"", "/search", "q", "", true, 50, 0});
    check(r.status == StatusCode::DeadlineExceeded, "retry aborted by deadline");
    check(r.attempts == 1, "no useless retry past deadline");
}

void test_bulkhead_isolates_slow_service() {
    ResilientGateway gw;
    RouteConfig rec_cfg = make_route("/recommend", FallbackPolicy::StaticDefault);
    rec_cfg.max_concurrent = 1;
    rec_cfg.static_fallback_body = "[\"popular\"]";
    gw.register_route(rec_cfg, 1, {{"r1"}});
    gw.register_route(make_route("/pay", FallbackPolicy::FailFast), 1, {{"p1"}});

    auto slow_req = gw.hold_bulkhead_permit("/recommend");
    check(slow_req.has_value(), "recommend bulkhead saturated");

    const GatewayResponse rec_resp = gw.handle({"", "/recommend", "u1", "", true, 500, 0});
    check(rec_resp.status == StatusCode::Degraded && rec_resp.body == "[\"popular\"]",
          "saturated recommend degrades cleanly");
    check(gw.metrics("/recommend").bulkhead_rejected == 1, "bulkhead rejection counted");

    const GatewayResponse pay_resp = gw.handle({"", "/pay", "ord1", "k1", true, 500, 0});
    check(pay_resp.status == StatusCode::Ok, "pay completely isolated from recommend brownout");
}

void test_circuit_breaker_trips_and_recovers() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/pay", FallbackPolicy::FailFast);
    cfg.max_attempts = 1;
    cfg.cb_min_calls = 4;
    cfg.cb_fail_rate = 0.5;
    cfg.cb_open_ms = 500;
    cfg.cb_half_open_probes = 2;
    gw.register_route(cfg, 1, {{"p1"}});
    gw.set_backend_fault("/pay", "p1", true);

    for (int i = 0; i < 4; ++i) {
        (void)gw.handle({"", "/pay", "k", "", true, 500, i * 10});
    }
    check(gw.breaker_state("/pay") == BreakerState::Open, "breaker opened");

    const GatewayResponse fast = gw.handle({"", "/pay", "k", "", true, 600, 100});
    check(fast.status == StatusCode::CircuitOpen && fast.attempts == 0, "fast-failed without RPC");

    // 后端恢复，cooldown 后两个探测成功 -> Closed。
    gw.set_backend_fault("/pay", "p1", false);
    check(gw.handle({"", "/pay", "k", "", true, 1000, 600}).status == StatusCode::Ok, "probe 1");
    check(gw.handle({"", "/pay", "k", "", true, 1000, 610}).status == StatusCode::Ok, "probe 2");
    check(gw.breaker_state("/pay") == BreakerState::Closed, "breaker recovered to Closed");
}

void test_retry_budget_prevents_storm() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/feed", FallbackPolicy::FailFast);
    cfg.max_attempts = 4;
    cfg.cb_min_calls = 1000;  // 隔离测试 retry budget
    cfg.retry_ratio = 0.2;
    cfg.retry_max_tokens = 2.0;
    cfg.retry_initial_tokens = 0.0;
    gw.register_route(cfg, 1, {{"f1"}});
    gw.set_backend_fault("/feed", "f1", true);

    for (int i = 0; i < 50; ++i) {
        (void)gw.handle({"", "/feed", "k", "", true, i * 10 + 500, i * 10});
    }
    check(gw.metrics("/feed").retries == 10, "50 requests at 0.2 ratio allow exactly 10 retries");
}

void test_fallback_static_default() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/recommend", FallbackPolicy::StaticDefault);
    cfg.static_fallback_body = "[\"default-list\"]";
    gw.register_route(cfg, 1, {{"r1"}});
    gw.set_backend_fault("/recommend", "r1", true);

    const GatewayResponse r = gw.handle({"", "/recommend", "u1", "", true, 500, 0});
    check(r.status == StatusCode::Degraded && r.degraded && r.body == "[\"default-list\"]",
          "static default fallback");
}

void test_fallback_stale_cache() {
    ResilientGateway gw;
    RouteConfig cfg = make_route("/profile", FallbackPolicy::StaleCache);
    cfg.cb_min_calls = 10;  // 单独验证缓存命中/未命中的降级行为
    gw.register_route(cfg, 1, {{"u1"}});

    const GatewayResponse warm = gw.handle({"", "/profile", "alice", "", true, 500, 0});
    check(warm.status == StatusCode::Ok, "warmed stale cache");

    gw.set_backend_fault("/profile", "u1", true);
    const GatewayResponse stale = gw.handle({"", "/profile", "alice", "", true, 500, 10});
    check(stale.status == StatusCode::Degraded && stale.degraded && stale.body == warm.body,
          "returns last good cached profile");

    const GatewayResponse miss = gw.handle({"", "/profile", "bob", "", true, 500, 20});
    check(miss.status == StatusCode::UpstreamError, "cache miss returns original error");
}

void test_fallback_fail_fast_critical() {
    ResilientGateway gw;
    gw.register_route(make_route("/pay", FallbackPolicy::FailFast), 1, {{"p1"}});
    gw.set_backend_fault("/pay", "p1", true);

    const GatewayResponse r = gw.handle({"", "/pay", "ord1", "", true, 500, 0});
    check(r.status == StatusCode::UpstreamError && !r.degraded, "critical route fails fast");
}

void test_end_to_end_chaos() {
    ResilientGateway gw;
    gw.register_tenant("t_ok", 10.0, 10.0);
    gw.register_tenant("t_flood", 1.0, 0.0);
    gw.register_route(make_route("/pay", FallbackPolicy::FailFast), 1, {{"p1"}, {"p2"}});
    gw.register_route(make_route("/profile", FallbackPolicy::StaleCache), 1, {{"u1"}});
    RouteConfig rec = make_route("/recommend", FallbackPolicy::StaticDefault);
    rec.max_concurrent = 1;
    rec.static_fallback_body = "[\"top\"]";
    gw.register_route(rec, 1, {{"r1"}});

    // 预热 /profile 缓存。
    check(gw.handle({"t_ok", "/profile", "alice", "", true, 500, 0}).status == StatusCode::Ok,
          "warm profile");
    // 同时注入：洪峰租户、/recommend 舱壁打满、/profile 宕机、/pay p1 提交后超时。
    check(gw.handle({"t_flood", "/pay", "f1", "", true, 500, 0}).status == StatusCode::Ok,
          "flood 1st ok");
    check(gw.handle({"t_flood", "/pay", "f2", "", true, 500, 0}).status == StatusCode::RateLimited,
          "flood 2nd rejected");

    auto hold = gw.hold_bulkhead_permit("/recommend");
    check(gw.handle({"t_ok", "/recommend", "a", "", true, 500, 0}).status == StatusCode::Degraded,
          "recommend degraded");

    gw.set_backend_fault("/profile", "u1", true);
    check(gw.handle({"t_ok", "/profile", "alice", "", true, 500, 0}).status == StatusCode::Degraded,
          "profile stale cache");

    gw.set_backend_fault("/pay", "p1", false, 0, true, 5);
    const GatewayResponse pay = gw.handle({"t_ok", "/pay", "ord-c", "k-c", true, 500, 10});
    check(pay.status == StatusCode::Ok, "pay succeeds via idempotent retry");
    check(gw.actual_executions("/pay") == 2, "only f1 and ord-c executed (no double charge)");
}

}  // namespace archdesign::test
