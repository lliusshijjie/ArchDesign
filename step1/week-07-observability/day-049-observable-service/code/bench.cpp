// bench.cpp
//
// 基准：5 万次完整服务请求管道（Lifecycle -> Trace -> Admission -> Plugins -> RED Metrics）。

#include <chrono>
#include <cstddef>
#include <iostream>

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
    constexpr int kReqs = 50'000;
    ServiceConfig cfg;
    cfg.service_name = "bench";
    cfg.keep_logs = false;
    ObservableService svc(cfg);
    svc.register_route("/ping", [](const ServiceRequest&) {
        return ServiceResponse{200, {}, "pong", "", ""};
    });
    svc.add_plugin({"hdr", 10, false, {},
                    [](ServiceRequest&, ServiceResponse& r) { r.headers["X-Ok"] = "1"; }});
    svc.start();

    const auto t0 = Clock::now();
    int ok = 0;
    for (int i = 0; i < kReqs; ++i) {
        if (svc.handle({"/ping", {}, "", Priority::Normal, i, 5}).status == 200) ++ok;
    }
    const auto us = elapsed_us(t0);

    std::cout << "== Day 49 Bench ==\n"
              << "  " << kReqs << " full-pipeline requests: " << us << "us (ok=" << ok << ")\n";
}

}  // namespace archdesign::test
