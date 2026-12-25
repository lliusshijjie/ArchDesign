#include "resilient_caller.hpp"

#include <algorithm>

namespace archdesign {

ResilientCaller::ResilientCaller(RetryPolicy retry_policy, RetryBudget& budget,
                                 CircuitBreaker& breaker, Bulkhead& bulkhead,
                                 Ms attempt_timeout_ms, std::uint64_t seed)
    : retry_policy_(retry_policy),
      budget_(budget),
      breaker_(breaker),
      bulkhead_(bulkhead),
      attempt_timeout_ms_(std::max<Ms>(1, attempt_timeout_ms)),
      rng_(seed) {}

CallResult ResilientCaller::call(DeadlineContext deadline, Ms now_ms, bool idempotent,
                                 const DownstreamFn& fn) {
    CallResult final_res;
    if (deadline.expired(now_ms)) {
        final_res.error = ErrorKind::DeadlineExceeded;
        return final_res;
    }

    // 每次原始请求为重试预算补充比例令牌。
    budget_.on_request();

    const int max_attempts = std::max(1, retry_policy_.max_attempts);
    Ms current_ms = now_ms;
    Ms total_latency = 0;

    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        const Ms remaining = deadline.remaining_ms(current_ms);
        if (remaining <= 0) {
            final_res.error = ErrorKind::DeadlineExceeded;
            final_res.latency_ms = total_latency;
            return final_res;
        }

        if (!breaker_.allow_request(current_ms)) {
            final_res.error = ErrorKind::CircuitOpen;
            final_res.latency_ms = total_latency;
            return final_res;
        }

        auto permit = bulkhead_.try_acquire();
        if (!permit.has_value()) {
            // 舱壁满未发出真实请求，释放 half-open 探测名额。
            breaker_.release_probe();
            final_res.error = ErrorKind::BulkheadFull;
            final_res.latency_ms = total_latency;
            return final_res;
        }

        const Ms effective_timeout = std::min(attempt_timeout_ms_, remaining);
        CallResult resp = fn(current_ms, effective_timeout);
        ++final_res.attempts;
        total_latency += resp.latency_ms;
        current_ms += resp.latency_ms;

        const bool ok = (resp.error == ErrorKind::Ok);
        breaker_.record_result(ok, resp.latency_ms, current_ms);

        if (ok) {
            final_res.error = ErrorKind::Ok;
            final_res.payload = resp.payload;
            final_res.latency_ms = total_latency;
            return final_res;
        }

        final_res.error = resp.error;
        if (attempt + 1 >= max_attempts) break;
        if (!is_retryable(resp.error)) break;
        if (retry_policy_.require_idempotent && !idempotent) break;

        if (!budget_.try_consume()) {
            final_res.error = ErrorKind::RetryBudgetExhausted;
            break;
        }

        const Ms backoff = retry_policy_.compute_backoff_ms(attempt, rng_);
        if (backoff >= deadline.remaining_ms(current_ms)) {
            final_res.error = ErrorKind::DeadlineExceeded;
            break;
        }

        current_ms += backoff;
        total_latency += backoff;
        ++final_res.retries_used;
    }

    final_res.latency_ms = total_latency;
    return final_res;
}

}  // namespace archdesign
