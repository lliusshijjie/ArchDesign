// tests_tenant.cpp
//
// Day 54 多租户隔离 14 项单元测试。

#include <map>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void test_drr_equal_weights_fairness() {
    WeightedFairQueue q(10);
    q.register_tenant("A", 1);
    q.register_tenant("B", 1);
    for (int i = 0; i < 40; ++i) {
        q.enqueue({"A", i, 10});
        q.enqueue({"B", i, 10});
    }
    std::map<std::string, int> served;
    for (int i = 0; i < 20; ++i) {
        auto p = q.dequeue();
        check(p.has_value(), "packet dequeued");
        ++served[p->tenant];
    }
    check(served["A"] == 10 && served["B"] == 10, "equal weights get exact 50/50 split");
}

void test_drr_weighted_proportional_share() {
    WeightedFairQueue q(10);
    q.register_tenant("gold", 3);
    q.register_tenant("free", 1);
    for (int i = 0; i < 80; ++i) {
        q.enqueue({"gold", i, 10});
        q.enqueue({"free", i, 10});
    }
    std::map<std::string, int> served;
    for (int i = 0; i < 40; ++i) {
        auto p = q.dequeue();
        check(p.has_value(), "packet dequeued");
        ++served[p->tenant];
    }
    check(served["gold"] == 30 && served["free"] == 10, "3:1 weights yield 30:10 share");
}

void test_drr_variable_packet_cost() {
    WeightedFairQueue q(10);
    q.register_tenant("heavy", 1);
    q.register_tenant("light", 1);
    for (int i = 0; i < 10; ++i) q.enqueue({"heavy", i, 35});  // 大于单轮 quantum
    for (int i = 0; i < 30; ++i) q.enqueue({"light", i, 10});

    std::map<std::string, int> cost_served;
    for (int i = 0; i < 20; ++i) {
        auto p = q.dequeue();
        check(p.has_value(), "variable cost packet served without deadlock");
        cost_served[p->tenant] += p->cost;
    }
    // 两租户按总字节/代价近似公平
    check(cost_served["heavy"] > 0 && cost_served["light"] > 0, "both tenants make progress");
}

void test_drr_idle_tenant_resets_deficit() {
    WeightedFairQueue q(10);
    q.register_tenant("A", 1);
    q.enqueue({"A", 1, 3});  // 剩余 deficit = 7
    auto p = q.dequeue();
    check(p.has_value() && q.empty(), "A drained");
    check(q.deficit_of("A") == 0, "idle tenant deficit reset to 0");
}

void test_per_tenant_queue_isolation() {
    WeightedFairQueue q(10);
    q.register_tenant("noisy", 1, 3);
    q.register_tenant("victim", 1, 3);
    check(q.enqueue({"noisy", 1, 10}), "n1");
    check(q.enqueue({"noisy", 2, 10}), "n2");
    check(q.enqueue({"noisy", 3, 10}), "n3");
    check(!q.enqueue({"noisy", 4, 10}), "noisy queue bounded and drops overflow");
    check(q.dropped_count("noisy") == 1, "noisy drop recorded");
    check(q.enqueue({"victim", 1, 10}), "victim queue unaffected by noisy overflow");
}

void test_cgroup_cpu_quota_throttling() {
    ResourceCgroup cg({50000, 100000, 256, 512});
    check(cg.consume_cpu(30000, 0), "first 30ms allowed");
    check(cg.consume_cpu(20000, 10), "next 20ms allowed");
    check(!cg.consume_cpu(1000, 20), "exceeding 50ms quota throttled");
    check(cg.cpu_throttled_count() == 1, "throttle counter incremented");
}

void test_cgroup_cpu_period_replenish() {
    ResourceCgroup cg({50000, 100000, 256, 512});
    check(cg.consume_cpu(50000, 0), "window 1 exhausted");
    check(!cg.consume_cpu(1000, 50), "still inside period 1");
    check(cg.consume_cpu(40000, 100), "replenished at 100ms period boundary");
    check(cg.cpu_remaining_us() == 10000, "remaining accurate");
}

void test_cgroup_memory_high_pressure() {
    ResourceCgroup cg({100000, 100000, 200, 300});
    check(cg.alloc_memory(150) == MemAllocStatus::Ok, "under high watermark is ok");
    check(cg.alloc_memory(100) == MemAllocStatus::HighPressure, "over high triggers pressure");
    check(cg.memory_used_mb() == 250 && cg.high_pressure_count() == 1,
          "memory allocated with pressure flag");
}

void test_cgroup_memory_max_oom_isolation() {
    ResourceCgroup cg_noisy({100000, 100000, 100, 200});
    ResourceCgroup cg_safe({100000, 100000, 100, 200});
    check(cg_noisy.alloc_memory(180) == MemAllocStatus::HighPressure, "noisy near cap");
    check(cg_noisy.alloc_memory(50) == MemAllocStatus::OomKilled, "noisy OOM killed at max");
    check(cg_noisy.memory_used_mb() == 180 && cg_noisy.oom_count() == 1,
          "failed alloc did not exceed max");
    check(cg_safe.alloc_memory(80) == MemAllocStatus::Ok, "sibling cgroup unaffected");
}

void test_isolator_guaranteed_quota_fairness() {
    TenantIsolator iso(0.0, 0.0, 10, 200);
    iso.register_tenant("t1", {10.0, 2.0, 5});
    iso.register_tenant("t2", {10.0, 2.0, 5});

    check(iso.try_acquire("t1", 0) == AdmissionStatus::AllowedGuaranteed, "t1 token 1");
    check(iso.try_acquire("t1", 0) == AdmissionStatus::AllowedGuaranteed, "t1 token 2");
    check(iso.try_acquire("t1", 0) == AdmissionStatus::ThrottledQuota, "t1 exhausted");
    check(iso.try_acquire("t2", 0) == AdmissionStatus::AllowedGuaranteed,
          "t2 guaranteed quota intact");
}

void test_isolator_work_conserving_burst_borrow() {
    TenantIsolator iso(10.0, 3.0, 10, 200);
    iso.register_tenant("solo", {10.0, 2.0, 10});
    iso.register_tenant("idle", {10.0, 2.0, 10});

    check(iso.try_acquire("solo", 0) == AdmissionStatus::AllowedGuaranteed, "g1");
    check(iso.try_acquire("solo", 0) == AdmissionStatus::AllowedGuaranteed, "g2");
    check(iso.try_acquire("solo", 0) == AdmissionStatus::AllowedBorrowed, "borrow 1");
    check(iso.try_acquire("solo", 0) == AdmissionStatus::AllowedBorrowed, "borrow 2");
    iso.release("solo");
    iso.release("solo");
}

void test_isolator_reclaims_burst_on_sibling_arrival() {
    TenantIsolator iso(10.0, 5.0, 10, 200);
    iso.register_tenant("noisy", {10.0, 2.0, 10});
    iso.register_tenant("sibling", {10.0, 2.0, 10});

    check(iso.try_acquire("noisy", 0) == AdmissionStatus::AllowedGuaranteed, "n g1");
    check(iso.try_acquire("noisy", 0) == AdmissionStatus::AllowedGuaranteed, "n g2");
    check(iso.try_acquire("noisy", 0) == AdmissionStatus::AllowedBorrowed, "n borrow while solo");

    // 兄弟租户到达并消费自己的保障配额
    check(iso.try_acquire("sibling", 10) == AdmissionStatus::AllowedGuaranteed,
          "sibling gets guaranteed slot");
    // 争用窗口内，noisy 不能再借用弹性池
    check(iso.try_acquire("noisy", 20) == AdmissionStatus::ThrottledQuota,
          "burst borrowing reclaimed immediately on sibling arrival");
}

void test_isolator_bulkhead_concurrency_isolation() {
    TenantIsolator iso(0.0, 0.0, 4, 200);
    iso.register_tenant("a", {100.0, 10.0, 2});
    iso.register_tenant("b", {100.0, 10.0, 2});

    check(iso.try_acquire("a", 0) == AdmissionStatus::AllowedGuaranteed, "a1");
    check(iso.try_acquire("a", 0) == AdmissionStatus::AllowedGuaranteed, "a2");
    check(iso.try_acquire("a", 0) == AdmissionStatus::ThrottledBulkhead, "a bulkhead hit");
    check(iso.try_acquire("b", 0) == AdmissionStatus::AllowedGuaranteed, "b bulkhead untouched");
    iso.release("a");
    check(iso.try_acquire("a", 0) == AdmissionStatus::AllowedGuaranteed, "a slot released");
}

void test_end_to_end() {
    WeightedFairQueue q(10);
    q.register_tenant("enterprise", 3, 10);
    q.register_tenant("starter", 1, 10);
    TenantIsolator iso(20.0, 5.0, 6, 150);
    iso.register_tenant("enterprise", {20.0, 6.0, 4});
    iso.register_tenant("starter", {10.0, 2.0, 2});
    ResourceCgroup starter_cg({40000, 100000, 128, 256});

    for (int i = 0; i < 6; ++i) q.enqueue({"enterprise", i, 10});
    for (int i = 0; i < 6; ++i) q.enqueue({"starter", i, 10});

    int ent_ok = 0, start_ok = 0;
    while (!q.empty()) {
        auto p = q.dequeue();
        if (!p) break;
        if (iso.try_acquire(p->tenant, 0) == AdmissionStatus::AllowedGuaranteed) {
            if (p->tenant == "enterprise") {
                ++ent_ok;
            } else if (starter_cg.consume_cpu(20000, 0)) {
                ++start_ok;
            }
            iso.release(p->tenant);
        }
    }
    check(ent_ok == 6 && start_ok == 2,
          "enterprise unimpacted while starter constrained by quota and cpu cgroup");
}

}  // namespace archdesign::test
