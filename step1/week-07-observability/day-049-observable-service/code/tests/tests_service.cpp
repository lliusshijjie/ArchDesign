// tests_service.cpp
//
// 验证可观测、可扩展服务骨架的端到端行为：日志/指标/追踪关联、尾采样、
// 插件链与故障隔离、自适应过载保护、优先级预留、基数保护与优雅关闭。

#include <stdexcept>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {
ObservableService make_service() {
    ServiceConfig cfg;
    cfg.service_name = "pay-api";
    cfg.initial_concurrency = 4.0;
    cfg.min_concurrency = 2.0;
    cfg.max_concurrency = 16.0;
    cfg.critical_reserved_slots = 1;
    cfg.pre_stop_delay_ms = 200;
    cfg.drain_timeout_ms = 500;
    cfg.tail_slow_threshold_ms = 100;
    ObservableService svc(cfg);
    svc.register_route("/pay", [](const ServiceRequest&) {
        return ServiceResponse{200, {}, "charged", "", ""};
    });
    svc.register_route("/fail", [](const ServiceRequest&) {
        return ServiceResponse{500, {}, "db_error", "", ""};
    });
    svc.start();
    return svc;
}
}  // namespace

void test_basic_request_and_correlation() {
    ObservableService svc = make_service();
    const ServiceResponse r = svc.handle({"/pay", {}, "order=1", Priority::Normal, 0, 10});
    check(r.status == 200 && r.body == "charged", "request ok");
    check(!r.trace_id.empty() && !r.span_id.empty(), "trace/span ids generated");
    check(svc.telemetry().logs().front().find(r.trace_id) != std::string::npos,
          "log correlated with trace_id");
}

void test_w3c_traceparent_propagation() {
    ObservableService svc = make_service();
    const std::string incoming = "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01";
    const ServiceResponse r =
        svc.handle({"/fail", {{"traceparent", incoming}}, "err", Priority::Normal, 0, 10});
    check(r.trace_id == "4bf92f3577b34da6a3ce929d0e0e4736", "kept upstream trace_id");
    check(r.span_id != "00f067aa0ba902b7", "generated fresh child span_id");
    check(svc.telemetry().kept_traces().front().parent_span_id == "00f067aa0ba902b7",
          "parent_span_id linked");
}

void test_structured_log_redacts_pii() {
    ObservableService svc = make_service();
    (void)svc.handle({"/pay", {}, "password=hunter2 Bearer secret-jwt", Priority::Normal, 0, 5});
    const std::string& line = svc.telemetry().logs().front();
    check(line.find("hunter2") == std::string::npos, "password redacted");
    check(line.find("secret-jwt") == std::string::npos, "Bearer token redacted");
    check(line.find("[REDACTED]") != std::string::npos, "redaction marker emitted");
}

void test_prometheus_red_metrics_and_scrape() {
    ObservableService svc = make_service();
    (void)svc.handle({"/pay", {}, "", Priority::Normal, 0, 15});
    (void)svc.handle({"/fail", {}, "", Priority::Normal, 1, 150});
    const std::string text = svc.telemetry().scrape_prometheus();
    check(text.find("http_requests_total{service=\"pay-api\",route=\"/pay\"} 1") !=
              std::string::npos,
          "pay request counted");
    check(text.find("http_errors_total{service=\"pay-api\",route=\"/fail\"} 1") !=
              std::string::npos,
          "fail error counted");
    check(text.find("# {trace_id=\"") != std::string::npos, "exemplar trace attached");
}

void test_tail_sampling_keeps_errors_and_slow() {
    ObservableService svc = make_service();
    (void)svc.handle({"/pay", {}, "", Priority::Normal, 0, 5});    // drop
    (void)svc.handle({"/pay", {}, "", Priority::Normal, 1, 150});  // keep (slow)
    (void)svc.handle({"/fail", {}, "", Priority::Normal, 2, 5});   // keep (error)
    check(svc.telemetry().kept_traces().size() == 2, "kept slow + error traces");
    check(svc.telemetry().dropped_traces() == 1, "dropped normal fast trace");
}

void test_plugin_chain_auth_short_circuit() {
    ObservableService svc = make_service();
    svc.add_plugin({"auth", 10, true,
                    [](ServiceRequest& req, ServiceResponse& resp) {
                        if (req.headers["Authorization"] != "Bearer ok") {
                            resp.status = 401;
                            resp.body = "unauthorized";
                            return PluginDecision::StopIteration;
                        }
                        return PluginDecision::Continue;
                    },
                    {}});
    check(svc.handle({"/pay", {}, "", Priority::Normal, 0, 5}).status == 401, "blocked");
    check(svc.handle({"/pay", {{"Authorization", "Bearer ok"}}, "", Priority::Normal, 1, 5})
                  .status == 200,
          "allowed");
}

void test_plugin_fault_isolation_fail_open_and_closed() {
    ObservableService svc = make_service();
    svc.add_plugin({"opt", 10, false,
                    [](ServiceRequest&, ServiceResponse&) -> PluginDecision {
                        throw std::runtime_error("optional boom");
                    },
                    {}});
    check(svc.handle({"/pay", {}, "", Priority::Normal, 0, 5}).status == 200, "fail-open survived");

    svc.add_plugin({"sec", 20, true,
                    [](ServiceRequest&, ServiceResponse&) -> PluginDecision {
                        throw std::runtime_error("security boom");
                    },
                    {}});
    check(svc.handle({"/pay", {}, "", Priority::Normal, 1, 5}).status == 500, "fail-closed aborted");
    check(svc.plugin_faults() == 3, "fault counter accurate");
}

void test_adaptive_overload_sheds_low_priority() {
    ObservableService svc = make_service();
    // initial_concurrency=4, critical_reserved=1 -> 非 Critical 最多占 3 个槽位
    check(svc.hold_in_flight(Priority::Normal), "1");
    check(svc.hold_in_flight(Priority::Normal), "2");
    check(svc.hold_in_flight(Priority::Normal), "3");

    const ServiceResponse shed = svc.handle({"/pay", {}, "", Priority::BestEffort, 0, 5});
    check(shed.status == 429, "best-effort shed to protect critical headroom");

    const ServiceResponse crit = svc.handle({"/pay", {}, "", Priority::Critical, 1, 5});
    check(crit.status == 200, "critical request used reserved slot");
}

void test_adaptive_limit_shrinks_on_high_latency() {
    ObservableService svc = make_service();
    (void)svc.handle({"/pay", {}, "", Priority::Normal, 0, 10});  // min_rtt = 10
    const double peak = svc.admission().limit();
    for (int i = 0; i < 6; ++i) {
        (void)svc.handle({"/pay", {}, "", Priority::Normal, i + 1, 200});
    }
    check(svc.admission().limit() < peak, "Vegas limit shrank under latency spike");
}

void test_shutdown_probes_and_prestop() {
    ObservableService svc = make_service();
    check(svc.liveness_ok() && svc.readiness_ok(), "running");
    svc.begin_shutdown(0);
    check(svc.liveness_ok() && !svc.readiness_ok(), "readiness false immediately");
    const ServiceResponse r = svc.handle({"/pay", {}, "", Priority::Normal, 50, 5});
    check(r.status == 200 && r.headers.at("Connection") == "close",
          "PreStopWait serves stale traffic with Connection: close");
}

void test_shutdown_draining_rejects_and_completes() {
    ObservableService svc = make_service();
    check(svc.hold_in_flight(Priority::Normal), "active request");
    svc.begin_shutdown(0);
    svc.advance_time(200);  // PreStopWait -> Draining
    check(svc.state() == ServiceState::Draining, "draining");
    check(svc.handle({"/pay", {}, "", Priority::Normal, 210, 5}).status == 503,
          "new requests rejected with 503 during drain");
    svc.release_in_flight(5);
    check(svc.state() == ServiceState::Stopped, "fast exit once drained");
}

void test_shutdown_deadline_aborts_and_runs_lifo_hooks() {
    ObservableService svc = make_service();
    std::vector<std::string> order;
    svc.register_shutdown_hook("db", [&]() { order.push_back("db"); });
    svc.register_shutdown_hook("flush", [&]() { order.push_back("flush"); });
    check(svc.hold_in_flight(Priority::Normal), "straggler");
    svc.begin_shutdown(0);
    svc.advance_time(200);  // Draining, deadline=700
    svc.advance_time(700);
    check(svc.state() == ServiceState::Stopped, "stopped at deadline");
    check(svc.aborted_on_shutdown() == 1, "straggler counted");
    check(order == std::vector<std::string>({"flush", "db"}), "LIFO teardown executed");
}

void test_cardinality_safe_route_metrics() {
    ObservableService svc = make_service();
    for (int i = 0; i < 20; ++i) {
        (void)svc.handle({"/users/" + std::to_string(i), {}, "", Priority::Normal, i, 5});
    }
    const std::string scraped = svc.telemetry().scrape_prometheus();
    check(scraped.find("route=\"__unmatched__\"") != std::string::npos,
          "unmatched routes collapsed to __unmatched__");
    check(scraped.find("/users/15") == std::string::npos, "no raw high-cardinality paths in metrics");
}

void test_end_to_end_chaos() {
    ObservableService svc = make_service();
    svc.add_plugin({"header", 10, false, {},
                    [](ServiceRequest&, ServiceResponse& resp) {
                        resp.headers["X-Service"] = "pay-api";
                    }});
    std::vector<std::string> hooks;
    svc.register_shutdown_hook("audit", [&]() { hooks.push_back("audit"); });

    // 正常 + 错误 + 未匹配路径 + PII
    (void)svc.handle({"/pay", {}, "password=xyz", Priority::Normal, 0, 5});
    (void)svc.handle({"/fail", {}, "err", Priority::Critical, 10, 150});
    (void)svc.handle({"/random/123", {}, "", Priority::BestEffort, 20, 5});

    // 优雅关闭
    svc.begin_shutdown(100);
    svc.advance_time(300);
    check(svc.state() == ServiceState::Stopped && hooks == std::vector<std::string>({"audit"}),
          "cleanly stopped after draining");
    check(svc.telemetry().total_requests() == 3 && svc.telemetry().total_errors() == 1,
          "accurate telemetry totals");
}

}  // namespace archdesign::test
