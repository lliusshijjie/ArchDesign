// demo.cpp
//
// 演示韧性网关 4 个破坏性实验：灰节点摘除、推荐服务舱壁隔离降级、
// 支付超时幂等防重扣与租户洪峰限流。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ResilientGateway gw;
    gw.register_tenant("normal", 100.0, 100.0);
    gw.register_tenant("spike", 2.0, 0.0);

    RouteConfig pay;
    pay.path = "/pay";
    pay.fallback_policy = FallbackPolicy::FailFast;
    pay.outlier_consecutive_errors = 2;
    gw.register_route(pay, 1, {{"p1"}, {"p2"}});

    RouteConfig rec;
    rec.path = "/recommend";
    rec.max_concurrent = 1;
    rec.fallback_policy = FallbackPolicy::StaticDefault;
    rec.static_fallback_body = "[\"popular-items\"]";
    gw.register_route(rec, 1, {{"r1"}});

    std::cout << "== 1. /pay 节点 p1 提交后超时 -> 幂等重试不双倍扣款 ==\n";
    gw.set_backend_fault("/pay", "p1", false, 0, true, 5);
    const GatewayResponse r_pay = gw.handle({"normal", "/pay", "order-1", "idem-1", true, 500, 0});
    std::cout << "  attempts=" << r_pay.attempts
              << ", from_idem_cache=" << r_pay.from_idempotency_cache
              << ", actual_executions=" << gw.actual_executions("/pay") << "\n\n";

    std::cout << "== 2. /recommend 舱壁打满 -> 静态降级，不影响 /pay ==\n";
    auto hold = gw.hold_bulkhead_permit("/recommend");
    const GatewayResponse r_rec = gw.handle({"normal", "/recommend", "u1", "", true, 500, 10});
    const GatewayResponse r_pay2 = gw.handle({"normal", "/pay", "order-2", "idem-2", true, 500, 10});
    std::cout << "  /recommend degraded=" << r_rec.degraded << ", body=" << r_rec.body << "\n"
              << "  /pay status=" << (r_pay2.status == StatusCode::Ok ? "Ok" : "Err") << "\n\n";

    std::cout << "== 3. 租户 10x 洪峰限流 ==\n";
    int ok = 0;
    int limited = 0;
    for (int i = 0; i < 10; ++i) {
        const GatewayResponse r = gw.handle({"spike", "/pay", "sp", "", true, 500, 20});
        if (r.status == StatusCode::Ok) ++ok;
        else if (r.status == StatusCode::RateLimited) ++limited;
    }
    std::cout << "  spike tenant: ok=" << ok << ", rate_limited=" << limited << "\n";
}

}  // namespace archdesign::test
