// resilient_caller.hpp
//
// 组合 Deadline、RetryPolicy、RetryBudget、CircuitBreaker 与 Bulkhead 的调用器。

#pragma once

#include <cstdint>
#include <functional>
#include <random>

#include "bulkhead.hpp"
#include "circuit_breaker.hpp"
#include "common.hpp"
#include "retry_policy.hpp"

namespace archdesign {

class ResilientCaller {
public:
    using DownstreamFn = std::function<CallResult(Ms attempt_now_ms, Ms timeout_ms)>;

    ResilientCaller(RetryPolicy retry_policy, RetryBudget& budget, CircuitBreaker& breaker,
                    Bulkhead& bulkhead, Ms attempt_timeout_ms, std::uint64_t seed = 42);

    CallResult call(DeadlineContext deadline, Ms now_ms, bool idempotent, const DownstreamFn& fn);

private:
    RetryPolicy retry_policy_;
    RetryBudget& budget_;
    CircuitBreaker& breaker_;
    Bulkhead& bulkhead_;
    Ms attempt_timeout_ms_;
    std::mt19937_64 rng_;
};

}  // namespace archdesign
