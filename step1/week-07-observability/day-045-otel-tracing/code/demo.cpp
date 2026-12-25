// demo.cpp
//
// 演示跨服务 W3C traceparent 传播、尾部采样与 TraceTree 重建。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    TraceCollector col({50, 150, 0.0, 100});
    Tracer gw("gateway");
    Tracer svc("order-svc");
    gw.set_sink([&](const Span& s) { col.ingest(s, s.end_ms); });
    svc.set_sink([&](const Span& s) { col.ingest(s, s.end_ms); });

    // 正常快请求（会被尾采样丢弃）
    Span ok = gw.start_root_span("GET /health", 0);
    gw.end_span(ok, 5);

    // 跨服务错误请求（会被尾采样保留）
    Span root = gw.start_root_span("POST /pay", 10);
    Headers h;
    inject_context(h, root.context());
    std::cout << "== 1. W3C traceparent ==\n  " << h["traceparent"] << "\n\n";
    Span child = svc.start_child_span(*extract_context(h), "charge", 15);
    child.status = SpanStatus::Error;
    svc.end_span(child, 35);
    gw.end_span(root, 40);

    col.flush(200);
    std::cout << "== 2. Tail Sampling 结果 ==\n"
              << "  kept=" << col.kept_count() << ", dropped=" << col.dropped_count() << "\n";
}

}  // namespace archdesign::test
