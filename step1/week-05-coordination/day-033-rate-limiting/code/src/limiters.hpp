// limiters.hpp
//
// 五种单机限流算法：固定窗口、滑动日志、滑动窗口计数、令牌桶、漏桶（平滑流出）。

#pragma once

#include <cstdint>
#include <deque>

#include "common.hpp"

namespace archdesign {

class FixedWindowLimiter {
public:
    FixedWindowLimiter(std::int64_t limit, Ms window_ms);
    RateLimitDecision allow(Ms now_ms, std::int64_t cost = 1);

private:
    std::int64_t limit_;
    Ms window_ms_;
    Ms current_window_ = -1;
    std::int64_t count_ = 0;
};

class SlidingWindowLogLimiter {
public:
    SlidingWindowLogLimiter(std::int64_t limit, Ms window_ms);
    RateLimitDecision allow(Ms now_ms);

private:
    std::int64_t limit_;
    Ms window_ms_;
    std::deque<Ms> timestamps_;
};

class SlidingWindowCounterLimiter {
public:
    SlidingWindowCounterLimiter(std::int64_t limit, Ms window_ms);
    RateLimitDecision allow(Ms now_ms);

private:
    std::int64_t limit_;
    Ms window_ms_;
    Ms current_window_ = -1;
    std::int64_t prev_count_ = 0;
    std::int64_t curr_count_ = 0;
};

class TokenBucketLimiter {
public:
    explicit TokenBucketLimiter(TokenBucketConfig config);
    RateLimitDecision allow(Ms now_ms, double cost = 1.0);
    bool can_allow(Ms now_ms, double cost = 1.0) const;
    double available_tokens(Ms now_ms) const;

private:
    double refilled_tokens(Ms now_ms) const;
    void refill(Ms now_ms);

    TokenBucketConfig config_;
    double tokens_ = 0.0;
    Ms last_refill_ms_ = 0;
    bool initialized_ = false;
};

class LeakyBucketLimiter {
public:
    explicit LeakyBucketLimiter(LeakyBucketConfig config);
    LeakyDecision allow(Ms now_ms);

private:
    LeakyBucketConfig config_;
    double water_ = 0.0;
    Ms last_leak_ms_ = 0;
    Ms next_release_ms_ = 0;
    bool initialized_ = false;
};

}  // namespace archdesign
