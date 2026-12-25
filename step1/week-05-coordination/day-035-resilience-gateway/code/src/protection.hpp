// protection.hpp
//
// 网关内置保护组件：TokenBucket、CircuitBreaker、Bulkhead、RetryBudget。

#pragma once

#include <cstdint>
#include <deque>
#include <optional>

#include "common.hpp"

namespace archdesign {

class TokenBucket {
public:
    TokenBucket(double capacity, double refill_per_sec);
    bool allow(Ms now_ms, double cost = 1.0);

private:
    double capacity_;
    double refill_per_sec_;
    double tokens_;
    Ms last_refill_ms_ = 0;
    bool initialized_ = false;
};

enum class BreakerState {
    Closed,
    Open,
    HalfOpen
};

class CircuitBreaker {
public:
    CircuitBreaker(std::size_t window_size, std::size_t min_calls, double fail_rate_threshold,
                   Ms open_duration_ms, int half_open_max_probes);

    bool allow(Ms now_ms);
    void release_probe();
    void record(bool success, Ms now_ms);
    BreakerState state() const;

private:
    void trip_open(Ms now_ms);

    std::size_t window_size_;
    std::size_t min_calls_;
    double fail_rate_threshold_;
    Ms open_duration_ms_;
    int half_open_max_probes_;

    BreakerState state_ = BreakerState::Closed;
    Ms open_until_ms_ = 0;
    int half_open_in_flight_ = 0;
    int half_open_successes_ = 0;
    std::deque<bool> window_;
};

class Bulkhead {
public:
    class Permit {
    public:
        Permit() = default;
        explicit Permit(Bulkhead* owner);
        Permit(const Permit&) = delete;
        Permit& operator=(const Permit&) = delete;
        Permit(Permit&& other) noexcept;
        Permit& operator=(Permit&& other) noexcept;
        ~Permit();
        void release();

    private:
        Bulkhead* owner_ = nullptr;
    };

    explicit Bulkhead(int max_concurrent);
    std::optional<Permit> try_acquire();
    int in_flight() const;

private:
    friend class Permit;
    void release_slot();

    int max_concurrent_;
    int in_flight_ = 0;
};

class RetryBudget {
public:
    RetryBudget(double max_tokens, double tokens_per_request, double initial_tokens);
    void on_request();
    bool try_consume();

private:
    double max_tokens_;
    double tokens_per_request_;
    double tokens_;
};

}  // namespace archdesign
