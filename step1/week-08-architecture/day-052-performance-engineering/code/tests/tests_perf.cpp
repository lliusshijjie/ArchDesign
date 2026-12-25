// tests_perf.cpp
//
// Day 52 性能工程 14 项单元测试。

#include <cmath>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {

bool approx(double a, double b, double eps = 1e-6) {
    return std::fabs(a - b) <= eps;
}

}  // namespace

void test_latency_exact_percentiles() {
    std::vector<double> samples;
    for (int i = 1; i <= 100; ++i) {
        samples.push_back(static_cast<double>(i));
    }
    auto s = compute_exact_summary(samples);
    check(s.count == 100, "count=100");
    check(approx(s.min_val, 1.0) && approx(s.max_val, 100.0), "min/max accurate");
    check(approx(s.mean, 50.5), "mean accurate");
    check(approx(s.p50, 50.0) && approx(s.p95, 95.0) && approx(s.p99, 99.0),
          "p50/p95/p99 accurate");

    auto empty = compute_exact_summary({});
    check(empty.count == 0 && approx(empty.p99, 0.0), "empty input handled safely");
}

void test_hdr_histogram_accuracy_bounds() {
    HdrHistogram hist(1, 1000000, 16);
    std::vector<double> exact;
    exact.reserve(10000);
    for (std::uint64_t i = 1; i <= 10000; ++i) {
        const std::uint64_t val = (i % 100 == 0) ? (50000 + i) : (100 + (i % 400));
        hist.record(val);
        exact.push_back(static_cast<double>(val));
    }
    auto h = hist.summary();
    auto e = compute_exact_summary(exact);
    check(h.count == e.count, "sample count matches");
    check(std::fabs(h.p50 - e.p50) / e.p50 < 0.07, "p50 within sub-bucket error bound");
    check(std::fabs(h.p99 - e.p99) / e.p99 < 0.07, "p99 within sub-bucket error bound");
    check(hist.bucket_count() < 500, "bounded log-linear bucket count");
}

void test_coordinated_omission_hides_stall() {
    ServerModel model{2.0, 1000.0, 500.0};
    auto closed = run_closed_loop(model, 10.0, 3000.0);
    auto open = run_open_loop(model, 10.0, 3000.0);

    auto cs = compute_exact_summary(closed);
    auto os = compute_exact_summary(open);
    check(cs.p95 < 10.0, "closed loop hides stall at p95");
    check(os.p95 > 100.0, "open loop captures queued stall requests at p95");
    check(open.size() > closed.size(), "open loop issues all scheduled arrivals");
}

void test_open_loop_exposes_true_tail_latency() {
    ServerModel model{1.0, 500.0, 300.0};
    auto open = run_open_loop(model, 10.0, 2000.0);
    auto s = compute_exact_summary(open);
    check(s.max_val >= 300.0, "max includes full stall");
    check(s.p90 > 150.0, "p90 reflects true queuing delay");
    check(s.p99 > 250.0, "p99 exposes severe tail latency");
}

void test_coordinated_omission_no_stall_matches() {
    ServerModel healthy{2.0, 0.0, 0.0};
    auto closed = compute_exact_summary(run_closed_loop(healthy, 10.0, 1000.0));
    auto open = compute_exact_summary(run_open_loop(healthy, 10.0, 1000.0));
    check(approx(closed.mean, 2.0) && approx(open.mean, 2.0),
          "without stalls closed and open loop agree");
    check(approx(closed.p99, open.p99), "p99 matches without stalls");
}

void test_profiler_self_vs_inclusive_time() {
    SampleProfiler prof;
    prof.record_stack({"main", "handle", "parse"}, 30);
    prof.record_stack({"main", "handle", "db_query"}, 60);
    prof.record_stack({"main", "gc"}, 10);

    check(prof.total_samples() == 100, "total=100");
    check(prof.inclusive_samples("main") == 100, "main inclusive=100");
    check(prof.self_samples("main") == 0, "main self=0");
    check(prof.inclusive_samples("handle") == 90, "handle inclusive=90");
    check(prof.self_samples("db_query") == 60, "db_query self=60");

    auto top = prof.top_self(2);
    check(top.size() == 2 && top[0].first == "db_query" && top[0].second == 60,
          "top self identifies hottest leaf");
}

void test_profiler_flamegraph_folded_export() {
    SampleProfiler prof;
    prof.record_stack({"main", "serve", "encode"}, 12);
    prof.record_stack({"main", "serve", "encode"}, 8);
    std::string folded = prof.export_folded_stacks();
    check(folded.find("main;serve;encode 20\n") != std::string::npos,
          "folded stack aggregates identical stacks");
}

void test_use_method_flags_saturated_resource() {
    ResourceSnapshot cpu{"cpu", 0.94, 0.45, 0.0};
    auto finding = evaluate_use(cpu);
    check(!finding.healthy, "saturated cpu is unhealthy");
    check(finding.high_utilization && finding.saturated && !finding.has_errors,
          "flags utilization and saturation");
    check(finding.diagnosis.find("saturation") != std::string::npos, "diagnosis mentions issue");
}

void test_use_method_healthy_resource_passes() {
    ResourceSnapshot disk{"nvme0", 0.40, 0.0, 0.0};
    auto finding = evaluate_use(disk);
    check(finding.healthy && !finding.high_utilization && !finding.saturated &&
              !finding.has_errors,
          "healthy resource passes USE check");
}

void test_mm1_queueing_formula_accuracy() {
    auto m = analyze_mm1(80.0, 100.0);
    check(m.stable, "rho=0.8 is stable");
    check(approx(m.rho, 0.8), "rho=0.8");
    check(approx(m.avg_response, 0.05), "W=1/(100-80)=0.05");
    check(approx(m.avg_wait, 0.04), "Wq=0.8/20=0.04");
    check(approx(m.avg_in_system, 4.0), "L=4");
    check(approx(m.avg_in_queue, 3.2), "Lq=3.2");
}

void test_mm1_utilization_hockey_stick() {
    auto m50 = analyze_mm1(50.0, 100.0);
    auto m95 = analyze_mm1(95.0, 100.0);
    check(m95.avg_response / m50.avg_response >= 9.9,
          "response time explodes 10x from 50% to 95% utilization");
}

void test_mm1_overloaded_unstable() {
    auto m1 = analyze_mm1(100.0, 100.0);
    auto m2 = analyze_mm1(120.0, 100.0);
    check(!m1.stable && !m2.stable, "rho >= 1 marked unstable");
}

void test_ab_benchmark_warmup_and_speedup() {
    // 前 2 个样本为冷启动毛刺，应被 warmup_count 过滤。
    std::vector<double> baseline = {500.0, 400.0, 20.0, 20.0, 20.0, 20.0};
    std::vector<double> candidate = {300.0, 250.0, 10.0, 10.0, 10.0, 10.0};
    auto cmp = compare_ab_trials(baseline, candidate, 2);
    check(cmp.baseline.count == 4 && cmp.candidate.count == 4, "warmup discarded");
    check(approx(cmp.mean_speedup, 2.0), "2x mean speedup");
    check(approx(cmp.delta_mean_pct, -50.0), "-50% latency reduction");
}

void test_end_to_end() {
    ServerModel before{2.0, 400.0, 200.0};
    ServerModel after{1.5, 0.0, 0.0};
    auto b = run_open_loop(before, 10.0, 1000.0);
    auto a = run_open_loop(after, 10.0, 1000.0);

    HdrHistogram hb(1, 100000, 16);
    HdrHistogram ha(1, 100000, 16);
    for (double x : b) hb.record(static_cast<std::uint64_t>(x * 10.0));
    for (double x : a) ha.record(static_cast<std::uint64_t>(x * 10.0));

    auto cmp = compare_ab_trials(b, a, 0);
    check(cmp.p99_speedup > 10.0, "removing stall yields >10x p99 speedup");
    check(hb.summary().p99 > ha.summary().p99 * 10.0, "HDR histogram confirms improvement");

    auto q = analyze_mm1(90.0, 100.0);
    auto u = evaluate_use({"api-worker", q.rho, 0.35, 0.0});
    check(q.stable && !u.healthy, "capacity model and USE align on saturation risk");
}

}  // namespace archdesign::test
