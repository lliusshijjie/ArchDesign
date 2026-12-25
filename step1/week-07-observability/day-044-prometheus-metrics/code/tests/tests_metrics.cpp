// tests_metrics.cpp
//
// 验证 Counter/reset/rate、Gauge、Histogram 累积桶/分位数/合并/Exemplar 与基数保护。

#include <cmath>
#include <string>

#include "test_support.hpp"

namespace archdesign::test {

void test_counter_monotonic_and_rate() {
    Counter c;
    c.inc(5);
    c.inc(-3);  // 负数必须忽略
    c.inc(15);
    check(c.value() == 20.0, "counter stays monotonic");
    check(Counter::compute_rate(10.0, 60.0, 10.0) == 5.0, "rate = 5/s");
}

void test_counter_reset_handling() {
    check(Counter::compute_increase(100.0, 12.0) == 12.0, "reset detected, increase=v2");
    check(Counter::compute_rate(100.0, 12.0, 4.0) == 3.0, "rate after reset = 3/s");
}

void test_gauge_inc_dec_set() {
    Gauge g;
    g.set(10);
    g.inc(5);
    g.dec(8);
    check(g.value() == 7.0, "gauge tracks current value");
}

void test_histogram_cumulative_buckets() {
    Histogram h({50, 10, 100});  // 构造时自动排序
    h.observe(5);
    h.observe(25);
    h.observe(80);
    h.observe(200);
    const auto& b = h.cumulative_buckets();
    check(b.size() == 4, "3 finite + +Inf");
    check(b[0] == 1 && b[1] == 2 && b[2] == 3 && b[3] == 4, "cumulative counts");
    check(h.sum() == 310.0 && h.count() == 4, "sum and count");
}

void test_histogram_quantile_p50_p95_p99() {
    Histogram h({10, 20, 50, 100, 200});
    for (int i = 1; i <= 100; ++i) h.observe(static_cast<double>(i));
    const double p50 = h.quantile(0.50);
    const double p95 = h.quantile(0.95);
    const double p99 = h.quantile(0.99);
    check(std::abs(p50 - 50.0) <= 5.0, "p50 near 50");
    check(std::abs(p95 - 95.0) <= 5.0, "p95 near 95");
    check(std::abs(p99 - 99.0) <= 5.0, "p99 near 99");
}

void test_histogram_quantile_edge_cases() {
    Histogram empty({10, 50});
    check(empty.quantile(0.95) == 0.0, "empty returns 0");

    Histogram over({10, 50});
    over.observe(500);
    check(over.quantile(0.99) == 50.0, "+Inf clamps to max finite bound");
}

void test_histogram_merge_across_instances() {
    Histogram a({10, 50, 100});
    Histogram b({10, 50, 100});
    for (int i = 0; i < 50; ++i) a.observe(8);
    for (int i = 0; i < 50; ++i) b.observe(80);
    check(a.merge(b), "merged histograms with identical bounds");
    check(a.count() == 100 && a.cumulative_buckets()[0] == 50 && a.cumulative_buckets()[2] == 100,
          "merged counts accurate");
    Histogram mismatch({10, 20});
    check(!a.merge(mismatch), "mismatched bounds rejected");
}

void test_histogram_exemplar_attached() {
    Histogram h({10, 50, 100});
    h.observe(75, Exemplar{"trace-xyz", 75, 1000});
    check(!h.exemplars()[0].has_value() && !h.exemplars()[1].has_value(),
          "exemplar only attached to lowest matching bucket");
    check(h.exemplars()[2].has_value() && h.exemplars()[2]->trace_id == "trace-xyz",
          "exemplar stored in le=100 bucket");
}

void test_labels_canonical_ordering() {
    const Labels l1{{"method", "GET"}, {"route", "/pay"}};
    const Labels l2{{"route", "/pay"}, {"method", "GET"}};
    check(canonical_labels(l1) == canonical_labels(l2), "canonical label key matches");
}

void test_cardinality_guard_caps_series() {
    MetricsRegistry reg(3);  // 最多允许 3 条正常序列，第 4 条起归入 __overflow__
    for (int i = 0; i < 10; ++i) {
        reg.counter("req_total", "requests", {{"user_id", "u" + std::to_string(i)}}).inc();
    }
    check(reg.cardinality_overflows() == 7, "7 unbounded user_id series redirected to overflow");
    check(reg.series_count("req_total") == 4, "3 normal + 1 overflow series");
}

void test_prometheus_text_exposition() {
    MetricsRegistry reg;
    reg.counter("http_requests_total", "Total requests", {{"method", "GET"}}).inc(3);
    reg.histogram("latency_ms", "Latency", {10, 50}, {{"route", "/a"}})
        .observe(25, Exemplar{"t123", 25, 999});
    const std::string text = reg.scrape();
    check(text.find("# TYPE http_requests_total counter") != std::string::npos, "counter header");
    check(text.find("http_requests_total{method=\"GET\"} 3") != std::string::npos, "counter line");
    check(text.find("latency_ms_bucket{route=\"/a\",le=\"+Inf\"} 1") != std::string::npos,
          "+Inf bucket");
    check(text.find("# {trace_id=\"t123\"} 25 999") != std::string::npos, "exemplar comment");
}

void test_red_metrics_helper() {
    MetricsRegistry reg;
    RedMetrics red(reg, "orders", {10, 50, 200});
    red.record_request("/create", false, 15);
    red.record_request("/create", true, 120, Exemplar{"err-trace", 120, 500});
    const std::string text = reg.scrape();
    check(text.find("http_requests_total{route=\"/create\",service=\"orders\"} 2") !=
              std::string::npos,
          "2 requests");
    check(text.find("http_errors_total{route=\"/create\",service=\"orders\"} 1") !=
              std::string::npos,
          "1 error");
}

void test_histogram_bucket_error_bounds() {
    Histogram h({10, 20, 40, 80, 160});
    for (int i = 0; i < 100; ++i) h.observe(100);  // 全部在 (80, 160] 桶
    const double p50 = h.quantile(0.5);
    check(p50 >= 80.0 && p50 <= 160.0, "estimated quantile bounded by bucket edges");
}

void test_end_to_end() {
    MetricsRegistry reg(10);
    RedMetrics red(reg, "pay", {5, 10, 25, 50, 100});
    for (int i = 1; i <= 100; ++i) {
        red.record_request("/charge", i % 20 == 0, static_cast<double>(i));
    }
    const std::string out = reg.scrape();
    check(out.find("http_requests_total") != std::string::npos, "scraped requests");
    check(out.find("http_errors_total") != std::string::npos, "scraped errors");
    check(out.find("http_request_duration_ms_bucket") != std::string::npos, "scraped histogram");
}

}  // namespace archdesign::test
