// bench.cpp
//
// 基准：10 万次韧性网关请求（/pay、/profile、/recommend 混合流量）。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}
}  // namespace

void run_bench() {
    constexpr int kRequests = 100'000;
    ResilientGateway gw;
    gw.register_tenant("bench", 1'000'000.0, 1'000'000.0);

    RouteConfig pay;
    pay.path = "/pay";
    pay.fallback_policy = FallbackPolicy::FailFast;
    gw.register_route(pay, 1, {{"p1"}, {"p2"}, {"p3"}});

    RouteConfig rec;
    rec.path = "/recommend";
    rec.fallback_policy = FallbackPolicy::StaticDefault;
    rec.static_fallback_body = "[]";
    gw.register_route(rec, 1, {{"r1"}, {"r2"}});

    int ok = 0;
    const auto t0 = Clock::now();
    for (int i = 0; i < kRequests; ++i) {
        const char* route = (i % 2 == 0) ? "/pay" : "/recommend";
        const GatewayResponse r = gw.handle({"bench", route, "k", "", true, i + 1000, i});
        if (r.status == StatusCode::Ok || r.status == StatusCode::Degraded) ++ok;
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 35 Bench ==\n"
              << "  " << kRequests << " mixed gateway requests: " << us << "us (ok=" << ok << ")\n"
              << "  /pay calls=" << gw.metrics("/pay").upstream_calls
              << ", /recommend calls=" << gw.metrics("/recommend").upstream_calls << "\n";
}

}  // namespace archdesign::test
