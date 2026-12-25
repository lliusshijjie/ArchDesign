#include "circuit_breaker.hpp"

#include <algorithm>

namespace archdesign {

CircuitBreaker::CircuitBreaker(CircuitBreakerConfig config) : config_(config) {}

bool CircuitBreaker::allow_request(Ms now_ms) {
    if (state_ == CircuitState::Closed) return true;

    if (state_ == CircuitState::Open) {
        if (now_ms < open_until_ms_) return false;
        state_ = CircuitState::HalfOpen;
        half_open_in_flight_ = 0;
        half_open_successes_ = 0;
    }

    // HalfOpen: 严格限制探测并发数。
    if (half_open_in_flight_ >= config_.half_open_max_probes) return false;
    ++half_open_in_flight_;
    return true;
}

void CircuitBreaker::release_probe() {
    if (state_ == CircuitState::HalfOpen && half_open_in_flight_ > 0) {
        --half_open_in_flight_;
    }
}

void CircuitBreaker::record_result(bool success, Ms latency_ms, Ms now_ms) {
    const bool slow = config_.slow_call_ms > 0 && latency_ms >= config_.slow_call_ms;
    const bool failed = !success;

    if (state_ == CircuitState::HalfOpen) {
        if (half_open_in_flight_ > 0) --half_open_in_flight_;
        if (failed || slow) {
            trip_open(now_ms);
            return;
        }
        ++half_open_successes_;
        if (half_open_successes_ >= config_.half_open_max_probes) {
            reset_to_closed();
        }
        return;
    }

    if (state_ == CircuitState::Open) return;

    window_.push_back(Sample{failed, slow});
    while (window_.size() > std::max<std::size_t>(1, config_.window_size)) {
        window_.pop_front();
    }

    if (window_.size() < config_.min_calls) return;

    std::size_t fail_cnt = 0;
    std::size_t slow_cnt = 0;
    for (const auto& s : window_) {
        if (s.failed) ++fail_cnt;
        if (s.slow) ++slow_cnt;
    }
    const double denom = static_cast<double>(window_.size());
    const double fail_rate = static_cast<double>(fail_cnt) / denom;
    const double slow_rate = static_cast<double>(slow_cnt) / denom;
    if (fail_rate >= config_.failure_rate_threshold ||
        slow_rate >= config_.slow_call_rate_threshold) {
        trip_open(now_ms);
    }
}

CircuitState CircuitBreaker::state() const { return state_; }

int CircuitBreaker::half_open_in_flight() const { return half_open_in_flight_; }

void CircuitBreaker::trip_open(Ms now_ms) {
    state_ = CircuitState::Open;
    open_until_ms_ = now_ms + config_.open_duration_ms;
    half_open_in_flight_ = 0;
    half_open_successes_ = 0;
    window_.clear();
}

void CircuitBreaker::reset_to_closed() {
    state_ = CircuitState::Closed;
    open_until_ms_ = 0;
    half_open_in_flight_ = 0;
    half_open_successes_ = 0;
    window_.clear();
}

}  // namespace archdesign
