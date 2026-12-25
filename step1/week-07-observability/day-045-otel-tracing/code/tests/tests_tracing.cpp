// tests_tracing.cpp
//
// 验证 W3C traceparent/baggage、父子 span、头部/尾部采样、Collector 内存上限与 TraceTree 重建。

#include "test_support.hpp"

namespace archdesign::test {

void test_w3c_parse_valid_traceparent() {
    const std::string hdr = "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01";
    const auto ctx = parse_traceparent(hdr);
    check(ctx.has_value(), "valid header parsed");
    check(ctx->trace_id == "4bf92f3577b34da6a3ce929d0e0e4736", "trace_id");
    check(ctx->span_id == "00f067aa0ba902b7", "span_id");
    check(ctx->is_sampled(), "sampled flag set");
}

void test_w3c_reject_invalid_traceparent() {
    check(!parse_traceparent("ff-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01").has_value(),
          "version ff rejected");
    check(!parse_traceparent("00-00000000000000000000000000000000-00f067aa0ba902b7-01").has_value(),
          "zero trace_id rejected");
    check(!parse_traceparent("00-4bf92f3577b34da6a3ce929d0e0e4736-0000000000000000-01").has_value(),
          "zero span_id rejected");
    check(!parse_traceparent("00-4BF92F3577B34DA6A3CE929D0E0E4736-00f067aa0ba902b7-01").has_value(),
          "uppercase hex rejected");
}

void test_w3c_inject_extract_roundtrip() {
    Headers h;
    const SpanContext orig{"4bf92f3577b34da6a3ce929d0e0e4736", "00f067aa0ba902b7", 0x01};
    inject_context(h, orig);
    inject_baggage(h, {{"tenant", "acme"}, {"tier", "vip"}});

    const auto extracted = extract_context(h);
    check(extracted.has_value() && extracted->trace_id == orig.trace_id &&
              extracted->span_id == orig.span_id && extracted->is_sampled(),
          "traceparent roundtrip");
    const auto bag = extract_baggage(h);
    check(bag.at("tenant") == "acme" && bag.at("tier") == "vip", "baggage roundtrip");
}

void test_root_and_child_span_lineage() {
    Tracer tracer("gw");
    Span root = tracer.start_root_span("HTTP GET", 0);
    Span child = tracer.start_child_span(root.context(), "db.query", 10);
    check(root.parent_span_id.empty(), "root has no parent");
    check(child.trace_id == root.trace_id, "same trace_id");
    check(child.parent_span_id == root.span_id, "child references root");
    check(child.span_id != root.span_id, "distinct span_ids");
}

void test_multi_service_rpc_propagation() {
    Tracer gw("gateway");
    Tracer order("order-svc");
    Tracer db("db-svc");

    Span s1 = gw.start_root_span("POST /order", 0);
    Headers h1;
    inject_context(h1, s1.context());

    Span s2 = order.start_child_span(*extract_context(h1), "create_order", 5);
    Headers h2;
    inject_context(h2, s2.context());

    Span s3 = db.start_child_span(*extract_context(h2), "INSERT", 10);
    check(s1.trace_id == s2.trace_id && s2.trace_id == s3.trace_id, "trace_id preserved across 3 hops");
    check(s3.parent_span_id == s2.span_id && s2.parent_span_id == s1.span_id, "parent chain intact");
}

void test_span_attributes_and_events() {
    Tracer tracer("api");
    Span s = tracer.start_root_span("work", 10);
    s.attributes["http.status_code"] = "200";
    s.events.push_back(SpanEvent{15, "cache_miss"});
    s.status = SpanStatus::Ok;
    tracer.end_span(s, 35);
    check(s.duration_ms() == 25, "duration 25ms");
    check(s.attributes.at("http.status_code") == "200", "attribute kept");
    check(s.events.size() == 1 && s.events[0].name == "cache_miss", "event kept");
}

void test_head_sampler_ratio_deterministic() {
    HeadSampler sampler(SamplerMode::TraceIdRatio, 0.5);
    const std::string tid = "4bf92f3577b34da6a3ce929d0e0e4736";
    const bool first = sampler.should_sample(tid, std::nullopt);
    for (int i = 0; i < 10; ++i) {
        check(sampler.should_sample(tid, std::nullopt) == first, "deterministic for same trace_id");
    }
}

void test_head_sampler_parent_based() {
    HeadSampler sampler(SamplerMode::ParentBased, 0.0);
    SpanContext sampled_parent{"4bf92f3577b34da6a3ce929d0e0e4736", "00f067aa0ba902b7", 0x01};
    SpanContext unsampled_parent{"4bf92f3577b34da6a3ce929d0e0e4736", "00f067aa0ba902b7", 0x00};
    check(sampler.should_sample(sampled_parent.trace_id, sampled_parent), "follows sampled parent");
    check(!sampler.should_sample(unsampled_parent.trace_id, unsampled_parent),
          "follows unsampled parent");
}

void test_tail_sampler_keeps_error_trace() {
    TraceCollector col({100, 500, 0.0, 100});
    Tracer tr("svc");
    Span root = tr.start_root_span("req", 0);
    root.end_ms = 20;
    Span child = tr.start_child_span(root.context(), "db", 5);
    child.end_ms = 15;
    child.status = SpanStatus::Error;
    col.ingest(root, 20);
    col.ingest(child, 20);
    col.flush(150);
    check(col.kept_count() == 1 && col.dropped_count() == 0, "error trace kept by tail sampler");
}

void test_tail_sampler_keeps_slow_trace() {
    TraceCollector col({100, 200, 0.0, 100});
    Tracer tr("svc");
    Span fast = tr.start_root_span("fast", 0);
    fast.end_ms = 50;
    Span slow = tr.start_root_span("slow", 0);
    slow.end_ms = 250;
    col.ingest(fast, 50);
    col.ingest(slow, 50);
    col.flush(200);
    check(col.kept_count() == 1 && col.dropped_count() == 1, "only slow trace kept");
    check(col.kept_traces().count(slow.trace_id) == 1, "slow trace present");
}

void test_tail_sampler_decision_wait_window() {
    TraceCollector col({100, 500, 0.0, 100});
    Tracer tr("svc");
    Span s = tr.start_root_span("op", 0);
    s.end_ms = 10;
    col.ingest(s, 10);
    col.flush(50);
    check(col.buffered_count() == 1 && col.kept_count() == 0 && col.dropped_count() == 0,
          "waits until decision_wait_ms elapses");
    col.flush(110);
    check(col.buffered_count() == 0 && col.dropped_count() == 1, "evaluated after wait");
}

void test_collector_memory_cap_evicts_oldest() {
    TraceCollector col({1000, 500, 0.0, 2});
    Tracer tr("svc");
    Span s1 = tr.start_root_span("1", 0);
    Span s2 = tr.start_root_span("2", 1);
    Span s3 = tr.start_root_span("3", 2);
    col.ingest(s1, 0);
    col.ingest(s2, 1);
    col.ingest(s3, 2);
    check(col.buffered_count() == 2 && col.evicted_count() == 1, "oldest evicted at memory cap");
}

void test_trace_tree_reconstruction_and_orphans() {
    Span root{"t", "r", "", "root", "gw", 0, 100, SpanStatus::Ok, true, {}, {}};
    Span c1{"t", "c1", "r", "child", "api", 10, 60, SpanStatus::Ok, true, {}, {}};
    Span orphan{"t", "o1", "missing", "orphan", "worker", 20, 80, SpanStatus::Ok, true, {}, {}};
    const TraceTree tree = build_trace_tree({root, c1, orphan});
    check(tree.roots == std::vector<std::string>({"r"}), "root found");
    check(tree.orphans == std::vector<std::string>({"o1"}), "orphan detected");
    check(tree.children.at("r") == std::vector<std::string>({"c1"}), "child linked");
    check(tree.total_duration_ms == 100, "total trace duration 100ms");
}

void test_end_to_end() {
    TraceCollector col({50, 100, 0.0, 100});
    Tracer gw("gw");
    gw.set_sink([&](const Span& s) { col.ingest(s, s.end_ms); });
    Tracer pay("pay");
    pay.set_sink([&](const Span& s) { col.ingest(s, s.end_ms); });

    Span s1 = gw.start_root_span("checkout", 0);
    Headers h;
    inject_context(h, s1.context());
    Span s2 = pay.start_child_span(*extract_context(h), "charge", 10);
    s2.status = SpanStatus::Error;
    pay.end_span(s2, 40);
    gw.end_span(s1, 50);

    col.flush(200);
    check(col.kept_count() == 1, "error trace kept");
    const TraceTree tree = build_trace_tree(col.kept_traces().at(s1.trace_id));
    check(tree.roots.size() == 1 && tree.children.at(s1.span_id).size() == 1, "2-span tree complete");
}

}  // namespace archdesign::test
