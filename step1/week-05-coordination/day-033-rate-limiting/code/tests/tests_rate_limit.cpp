// tests_rate_limit.cpp
//
// 验证固定/滑动窗口、令牌桶、漏桶、中心配额、批量租约、降级策略与多租户公平隔离。

#include <cmath>
#include <string>

#include "test_support.hpp"

namespace archdesign::test {

void test_fixed_window_boundary_spike() {
    FixedWindowLimiter lim(5, 1000);
    int allowed = 0;
    for (int i = 0; i < 5; ++i) {
        if (lim.allow(950).allowed) ++allowed;
    }
    for (int i = 0; i < 5; ++i) {
        if (lim.allow(1050).allowed) ++allowed;
    }
    check(allowed == 10, "fixed window allows 2x burst across boundary");
}

void test_sliding_window_log_exact() {
    SlidingWindowLogLimiter lim(5, 1000);
    int allowed = 0;
    for (int i = 0; i < 5; ++i) {
        if (lim.allow(950).allowed) ++allowed;
    }
    for (int i = 0; i < 5; ++i) {
        if (lim.allow(1050).allowed) ++allowed;
    }
    check(allowed == 5, "sliding window log blocks boundary 2x spike");
    check(lim.allow(1951).allowed, "slot freed after exact 1000ms");
}

void test_sliding_window_counter_smooth() {
    SlidingWindowCounterLimiter lim(10, 1000);
    for (int i = 0; i < 10; ++i) check(lim.allow(900).allowed, "fill prev window");
    // 在新窗口 50% 位置，上一窗口权重 0.5 -> 估算 5，仅允许再进 5 个。
    int allowed = 0;
    for (int i = 0; i < 10; ++i) {
        if (lim.allow(1500).allowed) ++allowed;
    }
    check(allowed == 5, "sliding window counter allows ~5 at midpoint");
}

void test_token_bucket_burst_and_refill() {
    TokenBucketLimiter tb({5.0, 10.0});
    for (int i = 0; i < 5; ++i) check(tb.allow(0).allowed, "burst consumes 5 tokens");
    const RateLimitDecision denied = tb.allow(0);
    check(!denied.allowed && denied.retry_after_ms == 100, "retry after 100ms for 1 token");

    check(tb.allow(100).allowed, "1 token refilled after 100ms");
    check(!tb.allow(100).allowed, "bucket empty again");
}

void test_token_bucket_weighted_cost() {
    TokenBucketLimiter tb({10.0, 5.0});
    check(tb.allow(0, 7.0).allowed, "heavy request consumes 7 tokens");
    check(!tb.allow(0, 4.0).allowed, "only 3 tokens remain");
    check(tb.allow(0, 3.0).allowed, "exact 3 tokens succeed");
    check(tb.allow(1000, 5.0).allowed, "5 tokens refilled after 1s");
}

void test_leaky_bucket_smoothing() {
    LeakyBucketLimiter lb({3.0, 10.0});  // 100ms/个
    const LeakyDecision d1 = lb.allow(0);
    const LeakyDecision d2 = lb.allow(0);
    const LeakyDecision d3 = lb.allow(0);
    const LeakyDecision d4 = lb.allow(0);

    check(d1.allowed && d1.scheduled_at_ms == 0, "1st scheduled at 0");
    check(d2.allowed && d2.scheduled_at_ms == 100, "2nd smoothed to 100ms");
    check(d3.allowed && d3.scheduled_at_ms == 200, "3rd smoothed to 200ms");
    check(!d4.allowed, "4th rejected when queue full");
}

void test_central_store_atomic_lua() {
    CentralQuotaStore store;
    const TokenBucketConfig cfg{4.0, 2.0};
    int ok = 0;
    for (int i = 0; i < 6; ++i) {
        if (store.eval_allow("api:u1", 0, cfg).allowed) ++ok;
    }
    check(ok == 4, "atomic central bucket grants exactly 4");
    check(store.rpc_count() == 6, "one RPC per central check");
}

void test_distributed_batch_amortizes_rpc() {
    CentralQuotaStore store;
    const TokenBucketConfig server_cfg{100.0, 100.0};
    QuotaBatchConfig batch_cfg;
    batch_cfg.batch_size = 20.0;
    batch_cfg.lease_ttl_ms = 5000;
    DistributedQuotaClient client(store, "svc:a", server_cfg, batch_cfg);

    int ok = 0;
    for (int i = 0; i < 100; ++i) {
        if (client.allow(100).allowed) ++ok;
    }
    check(ok == 100, "all 100 allowed");
    check(store.rpc_count() == 5, "batch size 20 cuts 100 RPCs down to 5");
}

void test_distributed_lease_expiry() {
    CentralQuotaStore store;
    const TokenBucketConfig server_cfg{20.0, 10.0};
    QuotaBatchConfig batch_cfg;
    batch_cfg.batch_size = 10.0;
    batch_cfg.lease_ttl_ms = 200;
    DistributedQuotaClient client(store, "svc:lease", server_cfg, batch_cfg);

    check(client.allow(0).allowed, "prefetch 10 tokens");
    check(client.local_tokens() == 9.0, "9 local tokens left");
    check(store.rpc_count() == 1, "1 RPC so far");

    // 超过 lease_ttl_ms 后本地令牌必须作废并重新向中心申请。
    check(client.allow(250).allowed, "re-acquires after lease expiry");
    check(store.rpc_count() == 2, "expired lease triggered refresh RPC");
}

void test_distributed_partial_batch() {
    CentralQuotaStore store;
    const TokenBucketConfig server_cfg{7.0, 0.0};  // 仅 7 个令牌，小于 batch_size=10
    QuotaBatchConfig batch_cfg;
    batch_cfg.batch_size = 10.0;
    batch_cfg.lease_ttl_ms = 1000;
    DistributedQuotaClient client(store, "svc:partial", server_cfg, batch_cfg);

    int ok = 0;
    for (int i = 0; i < 10; ++i) {
        if (client.allow(0).allowed) ++ok;
    }
    check(ok == 7, "partial batch grants remaining 7 tokens instead of wasting them");
}

void test_fail_open_vs_fail_closed() {
    CentralQuotaStore store;
    store.set_reachable(false);
    const TokenBucketConfig cfg{10.0, 10.0};

    QuotaBatchConfig open_cfg;
    open_cfg.fail_mode = FailMode::FailOpen;
    open_cfg.fallback_local_capacity = 2.0;
    open_cfg.fallback_refill_per_sec = 0.0;
    DistributedQuotaClient open_cli(store, "k", cfg, open_cfg);
    const RateLimitDecision d1 = open_cli.allow(0);
    check(d1.allowed && d1.from_fallback, "fail-open uses fallback");
    check(open_cli.allow(0).allowed, "fallback 2nd allowed");
    check(!open_cli.allow(0).allowed, "fallback caps emergency traffic");

    QuotaBatchConfig closed_cfg;
    closed_cfg.fail_mode = FailMode::FailClosed;
    DistributedQuotaClient closed_cli(store, "k", cfg, closed_cfg);
    check(!closed_cli.allow(0).allowed, "fail-closed denies during outage");
}

void test_tenant_isolation_fairness() {
    TenantQuotaManager mgr({10.0, 10.0});
    mgr.set_tenant_limit("noisy", {3.0, 0.0});
    mgr.set_tenant_limit("quiet", {3.0, 0.0});

    for (int i = 0; i < 3; ++i) check(mgr.allow("noisy", 0).allowed, "noisy uses own quota");
    check(!mgr.allow("noisy", 0).allowed, "noisy throttled");
    check(mgr.allow("quiet", 0).allowed, "quiet unaffected by noisy neighbor");
}

void test_global_cap_enforcement() {
    TenantQuotaManager mgr({4.0, 0.0});
    mgr.set_tenant_limit("a", {10.0, 0.0});
    mgr.set_tenant_limit("b", {10.0, 0.0});

    check(mgr.allow("a", 0).allowed, "1");
    check(mgr.allow("a", 0).allowed, "2");
    check(mgr.allow("b", 0).allowed, "3");
    check(mgr.allow("b", 0).allowed, "4");
    check(!mgr.allow("a", 0).allowed, "global cap reached");
    check(!mgr.allow("b", 0).allowed, "global cap blocks b too");
}

void test_end_to_end() {
    CentralQuotaStore store;
    const TokenBucketConfig server_cfg{30.0, 10.0};
    QuotaBatchConfig batch_cfg;
    batch_cfg.batch_size = 10.0;
    batch_cfg.lease_ttl_ms = 1000;
    batch_cfg.fail_mode = FailMode::FailOpen;
    batch_cfg.fallback_local_capacity = 3.0;

    DistributedQuotaClient c1(store, "shared", server_cfg, batch_cfg);
    DistributedQuotaClient c2(store, "shared", server_cfg, batch_cfg);
    int allowed = 0;
    for (int i = 0; i < 20; ++i) {
        if (c1.allow(0).allowed) ++allowed;
        if (c2.allow(0).allowed) ++allowed;
    }
    check(allowed == 30, "two nodes share exact central quota of 30");

    store.set_reachable(false);
    check(c1.allow(0).allowed, "degrades to local fallback during Redis outage");
}

}  // namespace archdesign::test
