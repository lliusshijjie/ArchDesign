// retry_policy.hpp
//
// 指数退避 + Jitter（None/Full/Equal）与基于令牌的比例重试预算（RetryBudget）。

#pragma once

#include <random>

#include "common.hpp"

namespace archdesign {

struct RetryPolicy {
    int max_attempts = 3;
    Ms base_delay_ms = 50;
    Ms max_delay_ms = 1000;
    JitterMode jitter = JitterMode::Full;
    bool require_idempotent = true;

    Ms compute_backoff_ms(int retry_index, std::mt19937_64& rng) const;
};

class RetryBudget {
public:
    RetryBudget(double max_tokens, double tokens_per_request, double initial_tokens = 0.0,
                double retry_cost = 1.0);

    void on_request();
    bool try_consume();
    double tokens() const;

private:
    double max_tokens_;
    double tokens_per_request_;
    double retry_cost_;
    double tokens_;
};

}  // namespace archdesign
