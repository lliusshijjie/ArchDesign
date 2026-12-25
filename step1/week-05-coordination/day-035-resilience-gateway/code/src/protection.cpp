#include "protection.hpp"

#include <algorithm>

namespace archdesign {

TokenBucket::TokenBucket(double capacity, double refill_per_sec)
    : capacity_(std::max(0.0, capacity)),
      refill_per_sec_(std::max(0.0, refill_per_sec)),
      tokens_(std::max(0.0, capacity)) {}

bool TokenBucket::allow(Ms now_ms, double cost) {
    if (!initialized_) {
        initialized_ = true;
        last_refill_ms_ = now_ms;
        tokens_ = capacity_;
    } else if (now_ms > last_refill_ms_ && refill_per_sec_ > 0.0) {
        const double elapsed_sec = static_cast<double>(now_ms - last_refill_ms_) / 1000.0;
        tokens_ = std::min(capacity_, tokens_ + elapsed_sec * refill_per_sec_);
        last_refill_ms_ = now_ms;
    }
    if (tokens_ + 1e-9 >= cost) {
        tokens_ = std::max(0.0, tokens_ - cost);
        return true;
    }
    return false;
}

CircuitBreaker::CircuitBreaker(std::size_t window_size, std::size_t min_calls,
                               double fail_rate_threshold, Ms open_duration_ms,
                               int half_open_max_probes)
    : window_size_(std::max<std::size_t>(1, window_size)),
      min_calls_(std::max<std::size_t>(1, min_calls)),
      fail_rate_threshold_(fail_rate_threshold),
      open_duration_ms_(std::max<Ms>(1, open_duration_ms)),
      half_open_max_probes_(std::max(1, half_open_max_probes)) {}

bool CircuitBreaker::allow(Ms now_ms) {
    if (state_ == BreakerState::Closed) return true;
    if (state_ == BreakerState::Open) {
        if (now_ms < open_until_ms_) return false;
        state_ = BreakerState::HalfOpen;
        half_open_in_flight_ = 0;
        half_open_successes_ = 0;
    }
    if (half_open_in_flight_ >= half_open_max_probes_) return false;
    ++half_open_in_flight_;
    return true;
}

void CircuitBreaker::release_probe() {
    if (state_ == BreakerState::HalfOpen && half_open_in_flight_ > 0) {
        --half_open_in_flight_;
    }
}

void CircuitBreaker::record(bool success, Ms now_ms) {
    if (state_ == BreakerState::HalfOpen) {
        if (half_open_in_flight_ > 0) --half_open_in_flight_;
        if (!success) {
            trip_open(now_ms);
            return;
        }
        ++half_open_successes_;
        if (half_open_successes_ >= half_open_max_probes_) {
            state_ = BreakerState::Closed;
            open_until_ms_ = 0;
            half_open_in_flight_ = 0;
            half_open_successes_ = 0;
            window_.clear();
        }
        return;
    }
    if (state_ == BreakerState::Open) return;

    window_.push_back(success);
    while (window_.size() > window_size_) window_.pop_front();
    if (window_.size() < min_calls_) return;

    std::size_t failures = 0;
    for (bool ok : window_) {
        if (!ok) ++failures;
    }
    if (static_cast<double>(failures) / static_cast<double>(window_.size()) >=
        fail_rate_threshold_) {
        trip_open(now_ms);
    }
}

BreakerState CircuitBreaker::state() const { return state_; }

void CircuitBreaker::trip_open(Ms now_ms) {
    state_ = BreakerState::Open;
    open_until_ms_ = now_ms + open_duration_ms_;
    half_open_in_flight_ = 0;
    half_open_successes_ = 0;
    window_.clear();
}

Bulkhead::Permit::Permit(Bulkhead* owner) : owner_(owner) {}

Bulkhead::Permit::Permit(Permit&& other) noexcept : owner_(other.owner_) {
    other.owner_ = nullptr;
}

Bulkhead::Permit& Bulkhead::Permit::operator=(Permit&& other) noexcept {
    if (this != &other) {
        release();
        owner_ = other.owner_;
        other.owner_ = nullptr;
    }
    return *this;
}

Bulkhead::Permit::~Permit() { release(); }

void Bulkhead::Permit::release() {
    if (owner_ != nullptr) {
        owner_->release_slot();
        owner_ = nullptr;
    }
}

Bulkhead::Bulkhead(int max_concurrent) : max_concurrent_(std::max(1, max_concurrent)) {}

std::optional<Bulkhead::Permit> Bulkhead::try_acquire() {
    if (in_flight_ >= max_concurrent_) return std::nullopt;
    ++in_flight_;
    return Permit(this);
}

int Bulkhead::in_flight() const { return in_flight_; }

void Bulkhead::release_slot() {
    if (in_flight_ > 0) --in_flight_;
}

RetryBudget::RetryBudget(double max_tokens, double tokens_per_request, double initial_tokens)
    : max_tokens_(std::max(0.0, max_tokens)),
      tokens_per_request_(std::max(0.0, tokens_per_request)),
      tokens_(std::min(std::max(0.0, max_tokens), std::max(0.0, initial_tokens))) {}

void RetryBudget::on_request() {
    tokens_ = std::min(max_tokens_, tokens_ + tokens_per_request_);
}

bool RetryBudget::try_consume() {
    if (tokens_ + 1e-9 < 1.0) return false;
    tokens_ = std::max(0.0, tokens_ - 1.0);
    return true;
}

}  // namespace archdesign
