// latency_stats.hpp
//
// Day 52 精确分位数统计与有界内存对数线性直方图（HdrHistogram）。

#pragma once

#include <cstdint>
#include <vector>

#include "common.hpp"

namespace archdesign {

LatencySummary compute_exact_summary(std::vector<double> samples);

class HdrHistogram {
public:
    HdrHistogram(std::uint64_t min_val = 1, std::uint64_t max_val = 1000000,
                 int sub_buckets_per_pow2 = 16);

    void record(std::uint64_t value);
    std::uint64_t quantile(double q) const;
    LatencySummary summary() const;

    std::uint64_t total_count() const { return total_count_; }
    std::size_t bucket_count() const { return counts_.size(); }
    void reset();

private:
    std::size_t index_for(std::uint64_t value) const;
    std::uint64_t value_for_index(std::size_t index) const;

    std::uint64_t min_val_ = 1;
    std::uint64_t max_val_ = 1000000;
    std::uint64_t sub_buckets_ = 16;
    int sub_bits_ = 4;
    std::vector<std::uint64_t> counts_;
    std::uint64_t total_count_ = 0;
    std::uint64_t recorded_min_ = 0;
    std::uint64_t recorded_max_ = 0;
    long double sum_ = 0.0;
};

}  // namespace archdesign
