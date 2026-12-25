// tests_pool.cpp
//
// 验证 ConcurrentBag 快路径/窃取/handoff、代理防误用、绕过探活窗口、泄漏检测、生命周期与并发安全。

#include <atomic>
#include <thread>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_borrow_and_return_basic() {
    PoolConfig cfg;
    cfg.min_idle = 2;
    cfg.max_size = 4;
    ConnectionPool pool(cfg, 0);
    {
        auto c = pool.borrow(0, 10);
        check(c.has_value(), "borrowed conn");
        check(pool.active_count() == 1 && pool.idle_count() == 1, "active/idle counts");
    }
    check(pool.active_count() == 0 && pool.idle_count() == 2, "returned on scope exit");
}

void test_thread_local_fast_path() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 2;
    ConnectionPool pool(cfg, 0);
    for (int i = 0; i < 5; ++i) {
        auto c = pool.borrow(0, i * 10);
        check(c.has_value(), "borrowed");
        c->close(i * 10 + 1);
    }
    check(pool.metrics().tl_hits == 5, "all 5 borrows hit worker-0 thread-local LIFO cache");
}

void test_steal_from_other_worker_cache() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 1;
    ConnectionPool pool(cfg, 0);
    auto c0 = pool.borrow(0, 0);
    const ConnId id = c0->id();
    c0->close(1);

    auto c1 = pool.borrow(1, 2);  // worker 1 窃取 worker 0 刚归还的连接
    check(c1.has_value() && c1->id() == id, "worker 1 stole connection");
    check(pool.metrics().shared_hits >= 1, "shared steal counted");
}

void test_proxy_double_close_safe() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 1;
    ConnectionPool pool(cfg, 0);
    auto c = pool.borrow(0, 0);
    c->close(1);
    c->close(2);  // 幂等双关不会损坏池计数
    check(pool.idle_count() == 1 && pool.active_count() == 0, "pool counts intact after double close");
}

void test_proxy_use_after_close_rejected() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 1;
    ConnectionPool pool(cfg, 0);
    auto c = pool.borrow(0, 0);
    check(c->execute("SELECT 1"), "open conn executes");
    c->close(1);
    check(!c->execute("SELECT 2"), "use-after-close rejected by proxy");
}

void test_max_pool_size_enforced() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 2;
    ConnectionPool pool(cfg, 0);
    auto c1 = pool.borrow(0, 0);
    auto c2 = pool.borrow(1, 0);
    auto c3 = pool.borrow(2, 0, 0);  // 无等待立即超时
    check(c1.has_value() && c2.has_value(), "first 2 succeeded");
    check(!c3.has_value() && pool.metrics().timeouts == 1, "3rd rejected at max_size");
}

void test_direct_handoff_to_waiter() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 1;
    ConnectionPool pool(cfg, 0);
    auto c1 = pool.borrow(0, 0);
    const ConnId id = c1->id();

    const auto waiter = pool.register_waiter();
    c1->close(10);  // 直接 handoff 给等待者，不经过空闲列表

    auto c2 = pool.take_handoff(waiter, 1, 10);
    check(c2.has_value() && c2->id() == id, "waiter received exact handed-off connection");
    check(pool.metrics().handoff_hits == 1, "handoff metric recorded");
}

void test_validation_bypass_window() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 1;
    cfg.alive_bypass_window_ms = 500;
    ConnectionPool pool(cfg, 0);

    {
        auto c = pool.borrow(0, 0);
        c->close(100);
    }
    {
        auto c = pool.borrow(0, 200);  // 距上次使用仅 100ms < 500ms -> 跳过探活
        c->close(250);
    }
    {
        auto c = pool.borrow(0, 1000);  // 距上次使用 750ms >= 500ms -> 触发探活
        c->close(1010);
    }
    check(pool.metrics().validation_skipped == 1, "recent reuse bypassed validation");
    check(pool.metrics().validation_runs == 2, "initial + stale reuse validated");
}

void test_broken_connection_evicted_and_replaced() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 2;
    cfg.alive_bypass_window_ms = 0;  // 每次都探活
    ConnectionPool pool(cfg, 0);

    ConnId bad_id = 0;
    {
        auto c = pool.borrow(0, 0);
        bad_id = c->id();
        c->close(1);
    }
    check(pool.kill_connection(bad_id), "killed connection");

    auto fresh = pool.borrow(0, 10);
    check(fresh.has_value() && fresh->id() != bad_id, "broken conn evicted and replaced");
    check(pool.metrics().evicted == 1, "eviction counted");
}

void test_leak_detection_reports_unreturned() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 2;
    cfg.leak_detection_threshold_ms = 500;
    ConnectionPool pool(cfg, 0);

    auto leaked = pool.borrow(7, 100);
    check(pool.housekeep(400).empty(), "not leaked yet at 300ms held");
    const auto reports = pool.housekeep(700);
    check(reports.size() == 1 && reports[0].worker_id == 7 && reports[0].held_ms == 600,
          "leak report captured worker and hold duration");
    check(pool.housekeep(900).empty(), "same borrow not double-reported");
    leaked->close(950);
}

void test_idle_timeout_preserves_min_idle() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 3;
    cfg.idle_timeout_ms = 500;
    ConnectionPool pool(cfg, 0);

    auto c1 = pool.borrow(0, 0);
    auto c2 = pool.borrow(1, 0);
    auto c3 = pool.borrow(2, 0);
    c1->close(10);
    c2->close(10);
    c3->close(10);
    check(pool.total_count() == 3, "grew to 3");

    (void)pool.housekeep(1000);
    check(pool.total_count() == 1, "evicted idle extras while preserving min_idle=1");
}

void test_max_lifetime_retires_gracefully() {
    PoolConfig cfg;
    cfg.min_idle = 1;
    cfg.max_size = 2;
    cfg.max_lifetime_ms = 1000;
    ConnectionPool pool(cfg, 0);

    auto c = pool.borrow(0, 0);
    const ConnId old_id = c->id();
    (void)pool.housekeep(1200);  // 借用中不强杀，标记 evict_on_return
    check(pool.active_count() == 1, "in-use conn not forcibly killed");
    c->close(1250);
    check(pool.metrics().evicted >= 1, "retired gracefully on return");

    auto c2 = pool.borrow(0, 1260);
    check(c2.has_value() && c2->id() != old_id, "new connection issued after retirement");
}

void test_multithreaded_contention_safety() {
    PoolConfig cfg;
    cfg.min_idle = 2;
    cfg.max_size = 4;
    ConnectionPool pool(cfg, 0);

    std::atomic<int> successes{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            for (int i = 0; i < 200; ++i) {
                auto c = pool.borrow(t, i, 200);
                if (c.has_value() && c->execute("PING")) {
                    ++successes;
                    c->close(i);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    check(successes.load() == 800, "all 800 concurrent borrows succeeded");
    check(pool.active_count() == 0, "zero leaked connections");
}

void test_end_to_end() {
    PoolConfig cfg;
    cfg.min_idle = 2;
    cfg.max_size = 3;
    cfg.alive_bypass_window_ms = 500;
    cfg.leak_detection_threshold_ms = 1000;
    ConnectionPool pool(cfg, 0);

    for (int i = 0; i < 10; ++i) {
        auto c = pool.borrow(0, i * 20);
        check(c.has_value() && c->execute("SELECT 1"), "fast path query");
        c->close(i * 20 + 5);
    }
    check(pool.metrics().tl_hits == 10, "100% TL fast-path hits");
    check(pool.metrics().validation_skipped == 9, "bypassed validation on 9 rapid reuses");
}

}  // namespace archdesign::test
