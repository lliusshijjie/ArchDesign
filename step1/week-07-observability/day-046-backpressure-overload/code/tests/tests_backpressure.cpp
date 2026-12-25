// tests_backpressure.cpp
//
// 验证 Reactive demand、有界丢弃/优先级/deadline 队列、CoDel、Vegas 与 Gradient 限流。

#include "test_support.hpp"

namespace archdesign::test {

void test_reactive_demand_bounds_delivery() {
    ReactiveStream s;
    for (int i = 1; i <= 5; ++i) s.publish(i);
    check(s.delivered().empty() && s.buffered_size() == 5, "zero demand delivers nothing");
    s.request(2);
    check(s.delivered() == std::vector<int>({1, 2}) && s.buffered_size() == 3, "delivered exact 2");
}

void test_reactive_incremental_demand_and_complete() {
    ReactiveStream s;
    s.request(3);
    s.publish(10);
    s.publish(20);
    check(s.pending_demand() == 1, "1 demand remaining");
    s.complete();
    check(s.completed() && s.delivered() == std::vector<int>({10, 20}), "completed cleanly");
}

void test_bounded_queue_drop_tail() {
    SheddingQueue q(2, DropPolicy::DropTail);
    check(q.enqueue({1, Priority::Normal, 0, 0}), "1");
    check(q.enqueue({2, Priority::Normal, 0, 0}), "2");
    check(!q.enqueue({3, Priority::Normal, 0, 0}), "3 dropped at tail");
    check(q.dequeue(0)->id == 1 && q.dequeue(0)->id == 2, "oldest preserved");
    check(q.dropped_overflow() == 1, "overflow counted");
}

void test_bounded_queue_drop_head() {
    SheddingQueue q(2, DropPolicy::DropHead);
    check(q.enqueue({1, Priority::Normal, 0, 0}), "1");
    check(q.enqueue({2, Priority::Normal, 0, 0}), "2");
    check(q.enqueue({3, Priority::Normal, 0, 0}), "3 evicts head 1");
    check(q.dequeue(0)->id == 2 && q.dequeue(0)->id == 3, "newest preserved");
    check(q.dropped_overflow() == 1, "overflow counted");
}

void test_priority_shedding_protects_critical() {
    SheddingQueue q(2, DropPolicy::PriorityShed);
    check(q.enqueue({1, Priority::BestEffort, 0, 0}), "best effort");
    check(q.enqueue({2, Priority::Normal, 0, 0}), "normal");
    check(q.enqueue({3, Priority::Critical, 0, 0}), "critical evicts best effort");
    check(!q.enqueue({4, Priority::BestEffort, 0, 0}), "best effort cannot evict higher prio");

    const auto a = q.dequeue(0);
    const auto b = q.dequeue(0);
    check(a->id == 2 && b->id == 3, "critical and normal preserved");
}

void test_deadline_expiry_sheds_doomed_work() {
    SheddingQueue q(4, DropPolicy::DropTail);
    check(q.enqueue({1, Priority::Normal, 0, 50}), "expires at 50");
    check(q.enqueue({2, Priority::Normal, 0, 200}), "expires at 200");
    const auto got = q.dequeue(100);
    check(got.has_value() && got->id == 2, "expired item skipped");
    check(q.dropped_expired() == 1, "expired count accurate");
}

void test_codel_passes_transient_burst() {
    CoDelQueue q({20, 100});
    q.enqueue({1, Priority::Normal, 0, 0});
    q.enqueue({2, Priority::Normal, 0, 0});
    check(q.dequeue(30).has_value(), "first high sojourn arms timer but does not drop");
    check(q.dequeue(40).has_value(), "still inside interval, not dropped");
    check(q.dropped_count() == 0, "transient burst survived");
}

void test_codel_sheds_standing_queue() {
    CoDelQueue q({20, 100});
    q.enqueue({1, Priority::Normal, 0, 0});
    q.enqueue({2, Priority::Normal, 0, 0});
    q.enqueue({3, Priority::Normal, 0, 0});
    check(q.dequeue(30)->id == 1, "arms first_above_time at 130ms");
    const auto kept = q.dequeue(140);  // 持续超过 interval，进入 dropping 并丢弃 id=2
    check(kept.has_value() && kept->id == 3, "dropped standing-queue item 2");
    check(q.is_dropping() && q.dropped_count() == 1, "CoDel entered dropping state");
}

void test_vegas_increases_limit_when_healthy() {
    VegasLimiter lim({10.0, 2.0, 50.0, 3.0, 6.0});
    const double initial = lim.limit();
    for (int i = 0; i < 5; ++i) {
        check(lim.try_acquire(), "acquired");
        lim.on_complete(10);  // RTT 稳定，est_queue = 0 < alpha
    }
    check(lim.limit() > initial, "limit increased under low RTT");
}

void test_vegas_decreases_limit_on_queueing() {
    VegasLimiter lim({20.0, 2.0, 50.0, 3.0, 6.0});
    check(lim.try_acquire(), "baseline");
    lim.on_complete(10);  // min_rtt = 10ms
    const double peak = lim.limit();

    for (int i = 0; i < 5; ++i) {
        check(lim.try_acquire(), "acquired");
        lim.on_complete(50);  // RTT 飙升 5x -> est_queue 远超 beta
    }
    check(lim.limit() < peak, "limit shrank on queueing delay");
}

void test_gradient_limiter_tracks_rtt_ratio() {
    GradientLimiter lim({10.0, 2.0, 50.0, 2.0, 0.5});
    check(lim.try_acquire(), "baseline");
    lim.on_complete(10);  // min_rtt = 10
    const double before = lim.limit();
    for (int i = 0; i < 10; ++i) {
        check(lim.try_acquire(), "acq");
        lim.on_complete(100);  // RTT 劣化 10x -> gradient clamped to 0.5
    }
    check(lim.limit() < before, "gradient limiter smoothly reduced concurrency");
}

void test_limiter_rejects_above_concurrency() {
    VegasLimiter lim({2.0, 1.0, 10.0, 3.0, 6.0});
    check(lim.try_acquire() && lim.try_acquire(), "filled limit=2");
    check(!lim.try_acquire() && lim.rejected_count() == 1, "3rd rejected");
    lim.on_complete(10);
    check(lim.try_acquire(), "slot freed after completion");
}

void test_littles_law_overload_protection() {
    // Little's Law: L = lambda * W；当吞吐上限为 10 req/100ms 时，保护 concurrency 防止无限排队
    VegasLimiter lim({5.0, 2.0, 20.0, 2.0, 4.0});
    int admitted = 0;
    int rejected = 0;
    for (int i = 0; i < 20; ++i) {
        if (lim.try_acquire()) ++admitted;
        else ++rejected;
    }
    check(admitted == 5 && rejected == 15, "shed excess load immediately instead of queuing forever");
}

void test_end_to_end() {
    SheddingQueue q(2, DropPolicy::PriorityShed);
    VegasLimiter lim({2.0, 1.0, 10.0, 1.0, 3.0});
    check(q.enqueue({1, Priority::BestEffort, 0, 50}), "low");
    check(q.enqueue({2, Priority::Normal, 0, 500}), "normal");
    check(q.enqueue({3, Priority::Critical, 0, 500}), "critical evicts low");

    int served = 0;
    while (auto item = q.dequeue(10)) {
        if (lim.try_acquire()) {
            ++served;
            lim.on_complete(10);
        }
    }
    check(served == 2, "served normal + critical");
}

}  // namespace archdesign::test
