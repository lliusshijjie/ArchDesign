// tests_resilience.cpp
//
// 验证 Deadline 传播、退避/抖动、幂等保护、重试预算、熔断器状态机与舱壁隔离。

#include <random>
#include <set>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_deadline_propagation_chain() {
    const DeadlineContext root{100};
    const DeadlineContext hop1 = root.child(20, 150);  // 受父 deadline 限制
    const DeadlineContext hop2 = hop1.child(60, 200);
    check(hop1.deadline_ms == 100, "hop1 inherits parent deadline");
    check(hop2.remaining_ms(60) == 40, "hop2 sees 40ms remaining");
    check(hop2.expired(100), "expired at 100ms");
}

void test_deadline_clamps_child_timeout() {
    RetryPolicy rp{1, 10, 100, JitterMode::None, true};
    RetryBudget budget(10, 0.2, 5.0);
    CircuitBreaker cb;
    Bulkhead bh(4);
    ResilientCaller caller(rp, budget, cb, bh, 500);

    Ms observed_timeout = -1;
    const CallResult res = caller.call(DeadlineContext{180}, 100, true, [&](Ms, Ms timeout_ms) {
        observed_timeout = timeout_ms;
        return CallResult{ErrorKind::Ok, "ok", 10, 0, 0};
    });
    check(res.error == ErrorKind::Ok, "call ok");
    check(observed_timeout == 80, "child timeout clamped to remaining deadline");
}

void test_backoff_exponential_and_cap() {
    RetryPolicy rp{5, 50, 180, JitterMode::None, true};
    std::mt19937_64 rng(1);
    check(rp.compute_backoff_ms(0, rng) == 50, "retry 0 = 50ms");
    check(rp.compute_backoff_ms(1, rng) == 100, "retry 1 = 100ms");
    check(rp.compute_backoff_ms(2, rng) == 180, "retry 2 capped at 180ms");
    check(rp.compute_backoff_ms(5, rng) == 180, "retry 5 capped at 180ms");
}

void test_backoff_full_jitter_spread() {
    RetryPolicy rp{3, 100, 1000, JitterMode::Full, true};
    std::mt19937_64 rng(99);
    std::set<Ms> samples;
    for (int i = 0; i < 30; ++i) {
        const Ms d = rp.compute_backoff_ms(1, rng);
        check(d >= 0 && d <= 200, "full jitter within [0, raw]");
        samples.insert(d);
    }
    check(samples.size() > 10, "jitter spreads retry timestamps");
}

void test_retry_idempotency_guard() {
    RetryPolicy rp{3, 10, 100, JitterMode::None, true};
    RetryBudget budget(10, 0.2, 10.0);
    CircuitBreaker cb;
    Bulkhead bh(4);
    ResilientCaller caller(rp, budget, cb, bh, 100);

    int calls = 0;
    const CallResult res = caller.call(DeadlineContext{1000}, 0, false, [&](Ms, Ms) {
        ++calls;
        return CallResult{ErrorKind::Timeout, "", 10, 0, 0};
    });
    check(calls == 1 && res.retries_used == 0, "non-idempotent request is NOT retried");
}

void test_retry_respects_deadline() {
    RetryPolicy rp{5, 100, 500, JitterMode::None, true};
    RetryBudget budget(10, 0.2, 10.0);
    CircuitBreaker cb;
    Bulkhead bh(4);
    ResilientCaller caller(rp, budget, cb, bh, 100);

    int calls = 0;
    const CallResult res = caller.call(DeadlineContext{80}, 0, true, [&](Ms, Ms) {
        ++calls;
        return CallResult{ErrorKind::Unavailable, "", 20, 0, 0};
    });
    check(calls == 1 && res.error == ErrorKind::DeadlineExceeded,
          "backoff exceeding remaining deadline aborts retry");
}

void test_retry_budget_caps_storm() {
    RetryBudget budget(5.0, 0.2, 0.0);
    int retries = 0;
    for (int i = 0; i < 100; ++i) {
        budget.on_request();
        if (budget.try_consume()) ++retries;
    }
    check(retries == 20, "0.2 token/req caps retries at exactly 20%");
}

void test_cb_closed_to_open() {
    CircuitBreakerConfig cfg;
    cfg.window_size = 6;
    cfg.min_calls = 4;
    cfg.failure_rate_threshold = 0.5;
    cfg.open_duration_ms = 500;
    CircuitBreaker cb(cfg);

    cb.record_result(true, 10, 0);
    cb.record_result(true, 10, 1);
    cb.record_result(false, 10, 2);
    check(cb.state() == CircuitState::Closed, "still closed under min_calls");
    cb.record_result(false, 10, 3);
    check(cb.state() == CircuitState::Open, "50% failure rate trips Open");
}

void test_cb_slow_call_trips() {
    CircuitBreakerConfig cfg;
    cfg.window_size = 4;
    cfg.min_calls = 4;
    cfg.failure_rate_threshold = 1.0;
    cfg.slow_call_ms = 100;
    cfg.slow_call_rate_threshold = 0.5;
    CircuitBreaker cb(cfg);

    cb.record_result(true, 10, 0);
    cb.record_result(true, 20, 1);
    cb.record_result(true, 150, 2);
    cb.record_result(true, 200, 3);
    check(cb.state() == CircuitState::Open, "50% slow calls trip breaker even with HTTP 200");
}

void test_cb_open_fast_fail_and_half_open() {
    CircuitBreakerConfig cfg;
    cfg.min_calls = 2;
    cfg.failure_rate_threshold = 0.5;
    cfg.open_duration_ms = 500;
    cfg.half_open_max_probes = 1;
    CircuitBreaker cb(cfg);

    cb.record_result(false, 10, 100);
    cb.record_result(false, 10, 100);
    check(!cb.allow_request(599), "fast-fail before open duration elapses");
    check(cb.allow_request(600), "transitions to HalfOpen and allows 1 probe");
    check(cb.state() == CircuitState::HalfOpen, "in HalfOpen");
    check(!cb.allow_request(601), "blocks extra concurrent probe");
}

void test_cb_half_open_recover_and_reopen() {
    CircuitBreakerConfig cfg;
    cfg.min_calls = 2;
    cfg.failure_rate_threshold = 0.5;
    cfg.open_duration_ms = 100;
    cfg.half_open_max_probes = 2;
    CircuitBreaker cb(cfg);

    // 失败探测 -> 重新打开
    cb.record_result(false, 10, 0);
    cb.record_result(false, 10, 0);
    check(cb.allow_request(100), "probe 1");
    cb.record_result(false, 10, 110);
    check(cb.state() == CircuitState::Open, "failed probe re-opens breaker");

    // 连续 2 次成功探测 -> 关闭恢复
    check(cb.allow_request(210), "probe 1 after cooldown");
    check(cb.allow_request(210), "probe 2 after cooldown");
    cb.record_result(true, 5, 220);
    cb.record_result(true, 5, 220);
    check(cb.state() == CircuitState::Closed, "two healthy probes close breaker");
}

void test_bulkhead_isolation() {
    BulkheadRegistry reg;
    reg.register_pool("recommend", 2);
    reg.register_pool("pay", 2);

    auto p1 = reg.get("recommend").try_acquire();
    auto p2 = reg.get("recommend").try_acquire();
    check(p1.has_value() && p2.has_value(), "recommend pool filled");
    check(!reg.get("recommend").try_acquire().has_value(), "recommend rejects 3rd");
    check(reg.get("recommend").rejected_count() == 1, "rejection recorded");

    auto pay1 = reg.get("pay").try_acquire();
    check(pay1.has_value(), "pay pool unaffected by recommend saturation");

    p1->release();
    check(reg.get("recommend").try_acquire().has_value(), "slot released via RAII");
}

void test_retry_storm_comparison() {
    constexpr int kRequests = 100;
    int naive_calls = 0;
    for (int i = 0; i < kRequests; ++i) {
        naive_calls += 4;  // 1 次原始 + 3 次盲目重试
    }

    RetryPolicy rp{4, 10, 100, JitterMode::None, true};
    RetryBudget budget(5.0, 0.2, 0.0);
    CircuitBreakerConfig cb_cfg;
    cb_cfg.min_calls = 5;
    cb_cfg.failure_rate_threshold = 0.5;
    cb_cfg.open_duration_ms = 10'000;
    CircuitBreaker cb(cb_cfg);
    Bulkhead bh(10);
    ResilientCaller caller(rp, budget, cb, bh, 50);

    int protected_calls = 0;
    for (int i = 0; i < kRequests; ++i) {
        (void)caller.call(DeadlineContext{i * 10 + 500}, i * 10, true, [&](Ms, Ms) {
            ++protected_calls;
            return CallResult{ErrorKind::Unavailable, "", 5, 0, 0};
        });
    }
    check(naive_calls == 400, "naive causes 4x storm");
    check(protected_calls < 20, "budget + circuit breaker cuts storm drastically");
}

void test_end_to_end() {
    RetryPolicy rp{3, 10, 100, JitterMode::None, true};
    RetryBudget budget(5.0, 0.2, 2.0);
    CircuitBreakerConfig cb_cfg;
    cb_cfg.min_calls = 4;
    cb_cfg.failure_rate_threshold = 0.75;
    cb_cfg.open_duration_ms = 100;
    CircuitBreaker cb(cb_cfg);
    Bulkhead bh(4);
    ResilientCaller caller(rp, budget, cb, bh, 50);

    int attempt = 0;
    const CallResult res = caller.call(DeadlineContext{500}, 0, true, [&](Ms, Ms) {
        ++attempt;
        if (attempt < 2) return CallResult{ErrorKind::Unavailable, "", 10, 0, 0};
        return CallResult{ErrorKind::Ok, "recovered", 10, 0, 0};
    });
    check(res.error == ErrorKind::Ok && res.payload == "recovered", "transient error recovered");
    check(res.attempts == 2 && res.retries_used == 1, "succeeded on 2nd attempt");
}

}  // namespace archdesign::test
