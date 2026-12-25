// common.hpp
//
// Day 52 性能工程核心数据结构。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Us = std::uint64_t;

struct LatencySummary {
    std::size_t count = 0;
    double min_val = 0.0;
    double mean = 0.0;
    double p50 = 0.0;
    double p90 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double p999 = 0.0;
    double max_val = 0.0;
};

struct ResourceSnapshot {
    std::string name;
    double utilization = 0.0;  // 0.0..1.0
    double saturation = 0.0;   // 队列深度/等待比例 >= 0
    double errors_per_sec = 0.0;
};

struct UseFinding {
    std::string name;
    bool healthy = true;
    bool high_utilization = false;
    bool saturated = false;
    bool has_errors = false;
    std::string diagnosis;
};

struct Mm1Metrics {
    bool stable = false;
    double rho = 0.0;           // lambda / mu
    double avg_wait = 0.0;      // Wq
    double avg_response = 0.0;  // W = 1 / (mu - lambda)
    double avg_in_queue = 0.0;  // Lq
    double avg_in_system = 0.0; // L
};

struct AbComparison {
    LatencySummary baseline;
    LatencySummary candidate;
    double mean_speedup = 1.0;
    double p99_speedup = 1.0;
    double delta_mean_pct = 0.0;
};

}  // namespace archdesign
