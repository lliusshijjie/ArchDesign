// common.hpp
//
// 限流与分布式配额的最小类型。

#pragma once

#include <cstdint>

namespace archdesign {

using Ms = std::int64_t;

enum class FailMode {
    FailOpen,
    FailClosed
};

struct RateLimitDecision {
    bool allowed = false;
    double remaining = 0.0;
    Ms retry_after_ms = 0;
    bool from_fallback = false;
};

struct LeakyDecision {
    bool allowed = false;
    Ms scheduled_at_ms = 0;
    double queue_depth = 0.0;
};

struct TokenBucketConfig {
    double capacity = 10.0;
    double refill_per_sec = 10.0;
};

struct LeakyBucketConfig {
    double capacity = 10.0;
    double leak_per_sec = 10.0;
};

struct QuotaBatchConfig {
    double batch_size = 10.0;
    Ms lease_ttl_ms = 1000;
    FailMode fail_mode = FailMode::FailClosed;
    double fallback_local_capacity = 0.0;
    double fallback_refill_per_sec = 0.0;
};

}  // namespace archdesign
