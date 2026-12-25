// demo.cpp
//
// 演示可观测服务骨架：W3C 追踪、脱敏日志、Prometheus RED 暴露、过载降级与优雅关闭。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ServiceConfig cfg;
    cfg.service_name = "checkout";
    cfg.initial_concurrency = 4.0;
    cfg.critical_reserved_slots = 1;
    cfg.pre_stop_delay_ms = 200;
    cfg.drain_timeout_ms = 500;
    cfg.tail_slow_threshold_ms = 100;

    ObservableService svc(cfg);
    svc.register_route("/pay", [](const ServiceRequest&) {
        return ServiceResponse{200, {}, "ok", "", ""};
    });
    svc.register_shutdown_hook("flush", []() { std::cout << "  [hook] flushed telemetry\n"; });
    svc.start();

    (void)svc.handle({"/pay", {}, "token=secret-abc", Priority::Normal, 0, 12});
    (void)svc.handle({"/pay", {}, "slow-op", Priority::Critical, 10, 150});
    (void)svc.handle({"/unknown/999", {}, "", Priority::BestEffort, 20, 5});

    std::cout << "== 1. 脱敏结构化日志 ==\n  " << svc.telemetry().logs().front() << "\n\n";
    std::cout << "== 2. Prometheus RED 指标 ==\n" << svc.telemetry().scrape_prometheus() << "\n";
    std::cout << "== 3. 优雅关闭 ==\n";
    svc.begin_shutdown(100);
    svc.advance_time(300);
    std::cout << "  kept_traces=" << svc.telemetry().kept_traces().size()
              << ", dropped_traces=" << svc.telemetry().dropped_traces()
              << ", hooks=" << svc.hooks_executed() << "\n";
}

}  // namespace archdesign::test
