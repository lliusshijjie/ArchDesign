// circuit_breaker.hpp
//
// 熔断器状态机（Closed -> Open -> HalfOpen）：支持失败率与慢调用率触发。

#pragma once

#include <deque>

#include "common.hpp"

namespace archdesign {

struct CircuitBreakerConfig {
    std::size_t window_size = 10;
    std::size_t min_calls = 5;
    double failure_rate_threshold = 0.5;
    Ms slow_call_ms = 500;
    double slow_call_rate_threshold = 1.0;
    Ms open_duration_ms = 1000;
    int half_open_max_probes = 2;
};

class CircuitBreaker {
public:
    explicit CircuitBreaker(CircuitBreakerConfig config = {});

    bool allow_request(Ms now_ms);
    void release_probe();
    void record_result(bool success, Ms latency_ms, Ms now_ms);
    CircuitState state() const;
    int half_open_in_flight() const;

private:
    struct Sample {
        bool failed = false;
        bool slow = false;
    };

    void trip_open(Ms now_ms);
    void reset_to_closed();

    CircuitBreakerConfig config_;
    CircuitState state_ = CircuitState::Closed;
    Ms open_until_ms_ = 0;
    int half_open_in_flight_ = 0;
    int half_open_successes_ = 0;
    std::deque<Sample> window_;
};

}  // namespace archdesign
