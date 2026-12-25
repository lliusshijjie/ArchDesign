// metrics.hpp
//
// Prometheus 核心指标类型：Counter（含 reset 处理）、Gauge 与累积 Histogram（含分位数/合并/Exemplar）。

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "common.hpp"

namespace archdesign {

class Counter {
public:
    void inc(double delta = 1.0);
    double value() const;

    static double compute_increase(double v1, double v2);
    static double compute_rate(double v1, double v2, double dt_sec);

private:
    double value_ = 0.0;
};

class Gauge {
public:
    void set(double v);
    void inc(double delta = 1.0);
    void dec(double delta = 1.0);
    double value() const;

private:
    double value_ = 0.0;
};

class Histogram {
public:
    explicit Histogram(std::vector<double> upper_bounds);

    void observe(double value, std::optional<Exemplar> exemplar = std::nullopt);
    double quantile(double q) const;
    bool merge(const Histogram& other);

    const std::vector<double>& bounds() const;
    const std::vector<std::uint64_t>& cumulative_buckets() const;
    const std::vector<std::optional<Exemplar>>& exemplars() const;
    double sum() const;
    std::uint64_t count() const;

private:
    std::vector<double> bounds_;
    std::vector<std::uint64_t> buckets_;  // size = bounds_.size() + 1 (+Inf)
    std::vector<std::optional<Exemplar>> exemplars_;
    double sum_ = 0.0;
    std::uint64_t count_ = 0;
};

}  // namespace archdesign
