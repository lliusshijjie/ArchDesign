// queue_model.cpp
//
// Day 52 USE 诊断、M/M/1 排队论与 A/B 基准实现。

#include "queue_model.hpp"

#include <sstream>

#include "latency_stats.hpp"

namespace archdesign {

UseFinding evaluate_use(const ResourceSnapshot& snap, double util_threshold,
                        double sat_threshold) {
    UseFinding f;
    f.name = snap.name;
    f.high_utilization = snap.utilization >= util_threshold;
    f.saturated = snap.saturation >= sat_threshold;
    f.has_errors = snap.errors_per_sec > 0.0;
    f.healthy = !(f.high_utilization || f.saturated || f.has_errors);

    if (f.healthy) {
        f.diagnosis = snap.name + ": healthy";
        return f;
    }
    std::ostringstream oss;
    oss << snap.name << ": issues=[";
    bool first = true;
    auto add = [&](const char* label) {
        if (!first) oss << ", ";
        oss << label;
        first = false;
    };
    if (f.high_utilization) add("high_utilization");
    if (f.saturated) add("saturation");
    if (f.has_errors) add("errors");
    oss << "]";
    f.diagnosis = oss.str();
    return f;
}

Mm1Metrics analyze_mm1(double lambda, double mu) {
    Mm1Metrics m;
    if (mu <= 0.0 || lambda < 0.0) {
        return m;
    }
    m.rho = lambda / mu;
    if (m.rho >= 1.0) {
        m.stable = false;
        return m;
    }
    m.stable = true;
    m.avg_response = 1.0 / (mu - lambda);
    m.avg_wait = m.rho / (mu - lambda);
    m.avg_in_system = m.rho / (1.0 - m.rho);
    m.avg_in_queue = (m.rho * m.rho) / (1.0 - m.rho);
    return m;
}

AbComparison compare_ab_trials(const std::vector<double>& baseline,
                               const std::vector<double>& candidate,
                               std::size_t warmup_count) {
    auto slice = [&](const std::vector<double>& v) {
        if (warmup_count >= v.size()) {
            return std::vector<double>{};
        }
        return std::vector<double>(v.begin() + static_cast<std::ptrdiff_t>(warmup_count),
                                   v.end());
    };

    AbComparison cmp;
    cmp.baseline = compute_exact_summary(slice(baseline));
    cmp.candidate = compute_exact_summary(slice(candidate));
    if (cmp.candidate.mean > 0.0) {
        cmp.mean_speedup = cmp.baseline.mean / cmp.candidate.mean;
    }
    if (cmp.candidate.p99 > 0.0) {
        cmp.p99_speedup = cmp.baseline.p99 / cmp.candidate.p99;
    }
    if (cmp.baseline.mean > 0.0) {
        cmp.delta_mean_pct = ((cmp.candidate.mean - cmp.baseline.mean) / cmp.baseline.mean) * 100.0;
    }
    return cmp;
}

}  // namespace archdesign
