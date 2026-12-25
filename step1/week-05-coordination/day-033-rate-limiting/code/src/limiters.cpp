#include "limiters.hpp"

#include <algorithm>
#include <cmath>

namespace archdesign {

FixedWindowLimiter::FixedWindowLimiter(std::int64_t limit, Ms window_ms)
    : limit_(std::max<std::int64_t>(0, limit)), window_ms_(std::max<Ms>(1, window_ms)) {}

RateLimitDecision FixedWindowLimiter::allow(Ms now_ms, std::int64_t cost) {
    const Ms win = now_ms / window_ms_;
    if (win != current_window_) {
        current_window_ = win;
        count_ = 0;
    }
    if (count_ + cost <= limit_) {
        count_ += cost;
        return RateLimitDecision{true, static_cast<double>(limit_ - count_), 0, false};
    }
    const Ms next_window_start = (win + 1) * window_ms_;
    return RateLimitDecision{false, static_cast<double>(std::max<std::int64_t>(0, limit_ - count_)),
                             std::max<Ms>(1, next_window_start - now_ms), false};
}

SlidingWindowLogLimiter::SlidingWindowLogLimiter(std::int64_t limit, Ms window_ms)
    : limit_(std::max<std::int64_t>(0, limit)), window_ms_(std::max<Ms>(1, window_ms)) {}

RateLimitDecision SlidingWindowLogLimiter::allow(Ms now_ms) {
    const Ms cutoff = now_ms - window_ms_;
    while (!timestamps_.empty() && timestamps_.front() <= cutoff) {
        timestamps_.pop_front();
    }
    if (static_cast<std::int64_t>(timestamps_.size()) < limit_) {
        timestamps_.push_back(now_ms);
        return RateLimitDecision{
            true, static_cast<double>(limit_ - static_cast<std::int64_t>(timestamps_.size())), 0,
            false};
    }
    const Ms retry = timestamps_.empty() ? window_ms_ : (timestamps_.front() + window_ms_ - now_ms);
    return RateLimitDecision{false, 0.0, std::max<Ms>(1, retry), false};
}

SlidingWindowCounterLimiter::SlidingWindowCounterLimiter(std::int64_t limit, Ms window_ms)
    : limit_(std::max<std::int64_t>(0, limit)), window_ms_(std::max<Ms>(1, window_ms)) {}

RateLimitDecision SlidingWindowCounterLimiter::allow(Ms now_ms) {
    const Ms win = now_ms / window_ms_;
    if (current_window_ < 0) {
        current_window_ = win;
    } else if (win > current_window_) {
        const Ms delta = win - current_window_;
        prev_count_ = (delta == 1) ? curr_count_ : 0;
        curr_count_ = 0;
        current_window_ = win;
    }

    const Ms elapsed = now_ms - current_window_ * window_ms_;
    const double prev_weight = 1.0 - (static_cast<double>(elapsed) / static_cast<double>(window_ms_));
    const double estimate = static_cast<double>(prev_count_) * std::max(0.0, prev_weight) +
                            static_cast<double>(curr_count_);

    if (estimate + 1.0 <= static_cast<double>(limit_) + 1e-9) {
        ++curr_count_;
        const double rem = std::max(0.0, static_cast<double>(limit_) - (estimate + 1.0));
        return RateLimitDecision{true, rem, 0, false};
    }
    const Ms retry = std::max<Ms>(1, (current_window_ + 1) * window_ms_ - now_ms);
    return RateLimitDecision{false, 0.0, retry, false};
}

TokenBucketLimiter::TokenBucketLimiter(TokenBucketConfig config)
    : config_(config), tokens_(std::max(0.0, config.capacity)) {}

double TokenBucketLimiter::refilled_tokens(Ms now_ms) const {
    if (!initialized_) return config_.capacity;
    if (now_ms <= last_refill_ms_ || config_.refill_per_sec <= 0.0) return tokens_;
    const double elapsed_sec = static_cast<double>(now_ms - last_refill_ms_) / 1000.0;
    return std::min(config_.capacity, tokens_ + elapsed_sec * config_.refill_per_sec);
}

void TokenBucketLimiter::refill(Ms now_ms) {
    if (!initialized_) {
        initialized_ = true;
        last_refill_ms_ = now_ms;
        tokens_ = std::max(0.0, config_.capacity);
        return;
    }
    if (now_ms <= last_refill_ms_) return;
    tokens_ = refilled_tokens(now_ms);
    last_refill_ms_ = now_ms;
}

bool TokenBucketLimiter::can_allow(Ms now_ms, double cost) const {
    return refilled_tokens(now_ms) + 1e-9 >= cost;
}

double TokenBucketLimiter::available_tokens(Ms now_ms) const { return refilled_tokens(now_ms); }

RateLimitDecision TokenBucketLimiter::allow(Ms now_ms, double cost) {
    refill(now_ms);
    if (cost <= 0.0) return RateLimitDecision{true, tokens_, 0, false};
    if (tokens_ + 1e-9 >= cost) {
        tokens_ = std::max(0.0, tokens_ - cost);
        return RateLimitDecision{true, tokens_, 0, false};
    }
    Ms retry_ms = 0;
    if (config_.refill_per_sec > 0.0) {
        const double deficit = cost - tokens_;
        retry_ms = static_cast<Ms>(std::ceil((deficit / config_.refill_per_sec) * 1000.0));
    }
    return RateLimitDecision{false, tokens_, std::max<Ms>(1, retry_ms), false};
}

LeakyBucketLimiter::LeakyBucketLimiter(LeakyBucketConfig config) : config_(config) {}

LeakyDecision LeakyBucketLimiter::allow(Ms now_ms) {
    if (!initialized_) {
        initialized_ = true;
        last_leak_ms_ = now_ms;
        next_release_ms_ = now_ms;
    } else if (now_ms > last_leak_ms_ && config_.leak_per_sec > 0.0) {
        const double leaked =
            (static_cast<double>(now_ms - last_leak_ms_) / 1000.0) * config_.leak_per_sec;
        water_ = std::max(0.0, water_ - leaked);
        last_leak_ms_ = now_ms;
    }

    if (water_ + 1.0 > config_.capacity + 1e-9) {
        return LeakyDecision{false, 0, water_};
    }

    const Ms interval_ms = config_.leak_per_sec > 0.0
                               ? static_cast<Ms>(std::ceil(1000.0 / config_.leak_per_sec))
                               : 0;
    const Ms scheduled = std::max(now_ms, next_release_ms_);
    next_release_ms_ = scheduled + interval_ms;
    water_ += 1.0;
    return LeakyDecision{true, scheduled, water_};
}

}  // namespace archdesign
