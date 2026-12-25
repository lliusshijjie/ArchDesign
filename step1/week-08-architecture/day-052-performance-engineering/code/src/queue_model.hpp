// queue_model.hpp
//
// Day 52 USE 方法诊断、M/M/1 排队论模型与 A/B 基准对比。

#pragma once

#include <vector>

#include "common.hpp"

namespace archdesign {

UseFinding evaluate_use(const ResourceSnapshot& snap, double util_threshold = 0.85,
                        double sat_threshold = 0.10);

Mm1Metrics analyze_mm1(double lambda, double mu);

AbComparison compare_ab_trials(const std::vector<double>& baseline,
                               const std::vector<double>& candidate,
                               std::size_t warmup_count = 0);

}  // namespace archdesign
