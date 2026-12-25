// common.hpp
//
// 韧性网关（Week 05 复盘）的最小类型定义。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Ms = std::int64_t;

enum class StatusCode {
    Ok,
    Degraded,
    RateLimited,
    BulkheadFull,
    CircuitOpen,
    Timeout,
    DeadlineExceeded,
    UpstreamError,
    NotFound
};

inline bool is_retryable_status(StatusCode code) {
    return code == StatusCode::Timeout || code == StatusCode::UpstreamError;
}

enum class FallbackPolicy {
    FailFast,
    StaticDefault,
    StaleCache
};

struct GatewayRequest {
    std::string tenant;
    std::string route;
    std::string key;
    std::string idempotency_key;
    bool idempotent = true;
    Ms deadline_ms = 1000;
    Ms now_ms = 0;
};

struct GatewayResponse {
    StatusCode status = StatusCode::Ok;
    std::string body;
    bool degraded = false;
    std::string backend_id;
    int attempts = 0;
    bool from_idempotency_cache = false;
};

struct RouteConfig {
    std::string path;
    Ms timeout_ms = 200;
    int max_attempts = 2;
    Ms base_backoff_ms = 20;
    Ms max_backoff_ms = 200;
    int max_concurrent = 4;
    std::size_t cb_window = 6;
    std::size_t cb_min_calls = 4;
    double cb_fail_rate = 0.5;
    Ms cb_open_ms = 1000;
    int cb_half_open_probes = 2;
    double retry_ratio = 0.25;
    double retry_max_tokens = 5.0;
    double retry_initial_tokens = 2.0;
    int outlier_consecutive_errors = 2;
    Ms outlier_ejection_ms = 1000;
    int outlier_max_ejection_percent = 50;
    FallbackPolicy fallback_policy = FallbackPolicy::FailFast;
    std::string static_fallback_body = "{}";
};

struct RouteMetrics {
    std::uint64_t total_requests = 0;
    std::uint64_t ok = 0;
    std::uint64_t degraded = 0;
    std::uint64_t rate_limited = 0;
    std::uint64_t bulkhead_rejected = 0;
    std::uint64_t circuit_open_rejected = 0;
    std::uint64_t retries = 0;
    std::uint64_t upstream_calls = 0;
    std::uint64_t errors = 0;
};

struct BackendSpec {
    std::string id;
    bool healthy = true;
    Ms latency_ms = 5;
    int fail_next_n = 0;
    bool always_fail = false;
    bool timeout_after_commit = false;
};

}  // namespace archdesign
