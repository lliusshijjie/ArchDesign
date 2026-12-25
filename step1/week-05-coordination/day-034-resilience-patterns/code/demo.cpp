// demo.cpp
//
// 演示 Deadline 传播、重试风暴对比（无保护 vs 预算+熔断）、舱壁隔离与熔断恢复。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. Retry Storm 对比（100 个请求，下游持续 Unavailable） ==\n";
    RetryPolicy rp{4, 10, 100, JitterMode::None, true};
    RetryBudget budget(5.0, 0.2, 0.0);
    CircuitBreakerConfig cb_cfg;
    cb_cfg.min_calls = 5;
    cb_cfg.failure_rate_threshold = 0.5;
    cb_cfg.open_duration_ms = 10'000;
    CircuitBreaker cb(cb_cfg);
    Bulkhead bh(8);
    ResilientCaller caller(rp, budget, cb, bh, 50);

    int protected_calls = 0;
    for (int i = 0; i < 100; ++i) {
        (void)caller.call(DeadlineContext{i * 10 + 500}, i * 10, true, [&](Ms, Ms) {
            ++protected_calls;
            return CallResult{ErrorKind::Unavailable, "", 5, 0, 0};
        });
    }
    std::cout << "  naive (4 attempts each): 400 downstream calls\n"
              << "  protected (budget+CB)  : " << protected_calls << " downstream calls\n\n";

    std::cout << "== 2. 熔断器 Half-Open 恢复 ==\n";
    check(cb.allow_request(11'000), "probe 1");
    check(cb.allow_request(11'000), "probe 2");
    cb.record_result(true, 5, 11'010);
    cb.record_result(true, 5, 11'010);
    std::cout << "  state after 2 healthy probes = "
              << (cb.state() == CircuitState::Closed ? "Closed" : "Open/HalfOpen") << "\n\n";

    std::cout << "== 3. 舱壁隔离 ==\n";
    BulkheadRegistry reg;
    reg.register_pool("recommend", 1);
    reg.register_pool("pay", 1);
    auto hold = reg.get("recommend").try_acquire();
    std::cout << "  recommend full -> allow=" << reg.get("recommend").try_acquire().has_value()
              << ", pay -> allow=" << reg.get("pay").try_acquire().has_value() << "\n";
}

}  // namespace archdesign::test
