// latency_stats.cpp
//
// Day 52 精确分位数与 HdrHistogram 实现。

#include "latency_stats.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>

namespace archdesign {

namespace {

double exact_quantile(const std::vector<double>& sorted, double q) {
    if (sorted.empty()) {
        return 0.0;
    }
    const double clamped = std::clamp(q, 0.0, 1.0);
    const std::size_t idx = static_cast<std::size_t>(
        std::ceil(clamped * static_cast<double>(sorted.size())));
    const std::size_t pos = (idx == 0) ? 0 : std::min(idx - 1, sorted.size() - 1);
    return sorted[pos];
}

int pow2_floor_log2(std::uint64_t v) {
    return static_cast<int>(63U - std::countl_zero(v));
}

std::uint64_t next_pow2_at_least_2(int n) {
    std::uint64_t v = 2;
    while (v < static_cast<std::uint64_t>(std::max(2, n))) {
        v <<= 1;
    }
    return v;
}

}  // namespace

LatencySummary compute_exact_summary(std::vector<double> samples) {
    LatencySummary s;
    if (samples.empty()) {
        return s;
    }
    std::sort(samples.begin(), samples.end());
    s.count = samples.size();
    s.min_val = samples.front();
    s.max_val = samples.back();
    const double total = std::accumulate(samples.begin(), samples.end(), 0.0);
    s.mean = total / static_cast<double>(samples.size());
    s.p50 = exact_quantile(samples, 0.50);
    s.p90 = exact_quantile(samples, 0.90);
    s.p95 = exact_quantile(samples, 0.95);
    s.p99 = exact_quantile(samples, 0.99);
    s.p999 = exact_quantile(samples, 0.999);
    return s;
}

HdrHistogram::HdrHistogram(std::uint64_t min_val, std::uint64_t max_val,
                           int sub_buckets_per_pow2)
    : min_val_(min_val),
      max_val_(std::max(min_val, max_val)),
      sub_buckets_(next_pow2_at_least_2(sub_buckets_per_pow2)),
      sub_bits_(pow2_floor_log2(sub_buckets_)) {
    const std::size_t num_buckets = index_for(max_val_) + 1;
    counts_.assign(num_buckets, 0);
}

std::size_t HdrHistogram::index_for(std::uint64_t value) const {
    const std::uint64_t v = std::clamp(value, min_val_, max_val_);
    if (v < sub_buckets_) {
        return static_cast<std::size_t>(v);
    }
    const int msb = pow2_floor_log2(v);
    const int group = msb - sub_bits_;
    const std::uint64_t sub_idx = (v >> group) - sub_buckets_;
    return static_cast<std::size_t>(sub_buckets_ +
                                    static_cast<std::uint64_t>(group) * sub_buckets_ + sub_idx);
}

std::uint64_t HdrHistogram::value_for_index(std::size_t index) const {
    if (index < sub_buckets_) {
        return static_cast<std::uint64_t>(index);
    }
    const std::uint64_t offset = static_cast<std::uint64_t>(index) - sub_buckets_;
    const int group = static_cast<int>(offset / sub_buckets_);
    const std::uint64_t rem = offset % sub_buckets_;
    const std::uint64_t low = (sub_buckets_ + rem) << group;
    const std::uint64_t half = (group > 0) ? (std::uint64_t{1} << (group - 1)) : 0ULL;
    return std::clamp(low + half, min_val_, max_val_);
}

void HdrHistogram::record(std::uint64_t value) {
    const std::uint64_t v = std::clamp(value, min_val_, max_val_);
    const std::size_t idx = index_for(v);
    ++counts_[idx];
    if (total_count_ == 0) {
        recorded_min_ = v;
        recorded_max_ = v;
    } else {
        if (v < recorded_min_) recorded_min_ = v;
        if (v > recorded_max_) recorded_max_ = v;
    }
    ++total_count_;
    sum_ += static_cast<long double>(v);
}

std::uint64_t HdrHistogram::quantile(double q) const {
    if (total_count_ == 0) {
        return 0;
    }
    const double clamped = std::clamp(q, 0.0, 1.0);
    const std::uint64_t target = std::max<std::uint64_t>(
        1, static_cast<std::uint64_t>(std::ceil(clamped * static_cast<double>(total_count_))));
    std::uint64_t running = 0;
    for (std::size_t i = 0; i < counts_.size(); ++i) {
        running += counts_[i];
        if (running >= target) {
            return value_for_index(i);
        }
    }
    return recorded_max_;
}

LatencySummary HdrHistogram::summary() const {
    LatencySummary s;
    if (total_count_ == 0) {
        return s;
    }
    s.count = static_cast<std::size_t>(total_count_);
    s.min_val = static_cast<double>(recorded_min_);
    s.max_val = static_cast<double>(recorded_max_);
    s.mean = static_cast<double>(sum_ / static_cast<long double>(total_count_));
    s.p50 = static_cast<double>(quantile(0.50));
    s.p90 = static_cast<double>(quantile(0.90));
    s.p95 = static_cast<double>(quantile(0.95));
    s.p99 = static_cast<double>(quantile(0.99));
    s.p999 = static_cast<double>(quantile(0.999));
    return s;
}

void HdrHistogram::reset() {
    std::fill(counts_.begin(), counts_.end(), 0ULL);
    total_count_ = 0;
    recorded_min_ = 0;
    recorded_max_ = 0;
    sum_ = 0.0;
}

}  // namespace archdesign
