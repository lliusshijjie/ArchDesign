// tests_leased_sched.cpp
//
// 验证带租约分布式任务调度器的幂等提交、优先级/能力派发、心跳续租、
// 过期回收、僵尸 GC fencing、指数退避重试、死信、取消、周期任务与协调者恢复。

#include "test_support.hpp"

namespace archdesign::test {

void test_submit_and_complete_basic() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 2);
    auto [tid, created] = sched.submit({"k1", "pay", "", 1, 3, 100, 500, 0, 0}, 0);
    check(created, "submitted");

    const auto grants = sched.tick(0);
    check(grants.size() == 1 && grants[0].task_id == tid, "dispatched");
    check(sched.finish_task(grants[0], "done", 50), "completed");
    check(store.get(tid).state == TaskState::Succeeded, "succeeded");
    check(store.sink().read("k1") == "done", "result written to fenced sink");
}

void test_idempotent_submission_dedup() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    auto [id1, c1] = sched.submit({"uniq", "p1", "", 0, 3, 100, 500, 0, 0}, 0);
    auto [id2, c2] = sched.submit({"uniq", "p1", "", 0, 3, 100, 500, 10, 0}, 10);
    check(c1 && !c2 && id1 == id2, "duplicate submission deduplicated");
    check(sched.metrics().deduped == 1, "dedup metric counted");
}

void test_priority_and_capability_dispatch() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("cpu-w", 1, {"cpu"});
    sched.register_worker("gpu-w", 1, {"gpu"});

    auto [low_id, ok1] = sched.submit({"l", "", "cpu", 1, 3, 100, 500, 0, 0}, 0);
    auto [high_id, ok2] = sched.submit({"h", "", "cpu", 10, 3, 100, 500, 0, 0}, 0);
    auto [gpu_id, ok3] = sched.submit({"g", "", "gpu", 5, 3, 100, 500, 0, 0}, 0);
    check(ok1 && ok2 && ok3, "all submitted");
    (void)low_id;

    const auto grants = sched.tick(0);
    check(grants.size() == 2, "both workers received 1 task");
    for (const auto& gr : grants) {
        if (gr.worker_id == "cpu-w") check(gr.task_id == high_id, "cpu worker got high prio");
        if (gr.worker_id == "gpu-w") check(gr.task_id == gpu_id, "gpu worker got gpu task");
    }
}

void test_worker_capacity_limit() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 2);
    for (int i = 0; i < 5; ++i) {
        (void)sched.submit({"k" + std::to_string(i), "", "", 0, 3, 100, 500, 0, 0}, 0);
    }
    const auto grants = sched.tick(0);
    check(grants.size() == 2 && sched.worker("w1").in_flight == 2, "capped at worker capacity 2");
}

void test_lease_heartbeat_prevents_reclaim() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    sched.register_worker("w2", 1);
    auto [tid, ok] = sched.submit({"hb", "", "", 0, 3, 100, 500, 0, 0}, 0);
    check(ok, "submitted");

    const auto g1 = sched.tick(0);
    check(g1.size() == 1 && sched.heartbeat(g1[0], 400), "renewed lease to 900");
    check(sched.tick(600).empty(), "not reclaimed while heartbeat alive");
    check(store.get(tid).lease_owner == g1[0].worker_id, "still owned by original worker");
}

void test_worker_crash_lease_expiry_reclaims() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    sched.register_worker("w2", 1);
    auto [tid, ok] = sched.submit({"crash", "", "", 0, 3, 100, 500, 0, 0}, 0);
    check(ok, "submitted");

    const auto g1 = sched.tick(0);
    sched.set_worker_alive(g1[0].worker_id, false);
    const auto g2 = sched.tick(500);
    check(g2.size() == 1 && g2[0].task_id == tid, "reclaimed and redispatched");
    check(g2[0].worker_id != g1[0].worker_id, "moved to alive worker");
    check(g2[0].fencing_token > g1[0].fencing_token, "higher fencing token issued");
}

void test_zombie_gc_pause_blocked_by_fencing() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    sched.register_worker("w2", 1);
    auto [tid, ok] = sched.submit({"gc", "", "", 0, 3, 100, 500, 0, 0}, 0);
    check(ok, "submitted");

    const auto g1 = sched.tick(0);
    sched.set_worker_alive(g1[0].worker_id, false);
    const auto g2 = sched.tick(600);
    check(g2.size() == 1, "re-leased to w2");

    // 僵尸 worker 醒来后尝试续租和提交结果，全部必须被 fencing 拒绝！
    check(!sched.heartbeat(g1[0], 610), "stale heartbeat rejected");
    check(!sched.finish_task(g1[0], "stale-result", 620), "stale complete rejected");
    check(sched.finish_task(g2[0], "fresh-result", 630), "valid owner completes");
    check(store.get(tid).result == "fresh-result", "result protected");
    check(store.sink().read("gc") == "fresh-result", "sink protected");
}

void test_retry_with_exponential_backoff() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    auto [tid, ok] = sched.submit({"rt", "", "", 0, 3, 100, 500, 0, 0}, 0);
    check(ok, "submitted");

    const auto g1 = sched.tick(0);
    check(sched.fail_task(g1[0], true, 10), "attempt 1 failed -> backoff 100ms");
    check(store.get(tid).next_run_at_ms == 110, "scheduled at 110ms");
    check(sched.tick(100).empty(), "not ready before backoff expires");

    const auto g2 = sched.tick(110);
    check(g2.size() == 1 && sched.fail_task(g2[0], true, 120), "attempt 2 failed -> backoff 200ms");
    check(store.get(tid).next_run_at_ms == 320, "exponential backoff doubled to 200ms");
}

void test_max_attempts_moves_to_dead_letter() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    auto [tid, ok] = sched.submit({"dlq", "", "", 0, 2, 10, 500, 0, 0}, 0);
    check(ok, "submitted");

    const auto g1 = sched.tick(0);
    check(sched.fail_task(g1[0], true, 0), "attempt 1 failed");
    const auto g2 = sched.tick(20);
    check(sched.fail_task(g2[0], true, 20), "attempt 2 failed -> DLQ");
    check(store.get(tid).state == TaskState::DeadLetter, "moved to DeadLetter");
    check(sched.metrics().dead_lettered == 1, "DLQ metric incremented");
}

void test_non_retryable_fails_immediately() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    auto [tid, ok] = sched.submit({"bad", "", "", 0, 5, 100, 500, 0, 0}, 0);
    check(ok, "submitted");

    const auto g = sched.tick(0);
    check(sched.fail_task(g[0], false, 0), "non-retryable error");
    check(store.get(tid).state == TaskState::DeadLetter, "immediately dead-lettered");
}

void test_cancel_pending_and_leased() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    auto [t1, ok1] = sched.submit({"c1", "", "", 0, 3, 100, 500, 0, 0}, 0);
    auto [t2, ok2] = sched.submit({"c2", "", "", 0, 3, 100, 500, 0, 0}, 0);
    check(ok1 && ok2, "submitted");

    const auto g = sched.tick(0);
    check(g.size() == 1, "one leased");
    check(sched.cancel_task(t1) && sched.cancel_task(t2), "cancelled both");
    check(sched.worker("w1").in_flight == 0, "worker slot freed after cancel");
    check(!sched.finish_task(g[0], "late", 10), "cancelled task cannot finish");
}

void test_periodic_job_rearms_idempotently() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 1);
    auto [tid, ok] = sched.submit({"cron", "", "", 0, 3, 100, 500, 0, 1000}, 0);
    check(ok, "submitted periodic job");

    const auto g1 = sched.tick(0);
    check(g1.size() == 1 && sched.finish_task(g1[0], "run0", 50), "period 0 done");
    check(sched.tick(500).empty(), "next period not due yet");
    const auto g2 = sched.tick(1050);
    check(g2.size() == 1 && g2[0].task_id != tid, "period 1 scheduled idempotently");
}

void test_coordinator_crash_and_recover() {
    TaskStore store;
    TaskStoreSnapshot snap;
    LeaseGrant g1;
    {
        LeasedTaskScheduler sched1(store);
        sched1.register_worker("w1", 1);
        (void)sched1.submit({"rec", "", "", 0, 3, 100, 500, 0, 0}, 0);
        g1 = sched1.tick(0).front();
        snap = store.export_snapshot();
    }

    // 模拟全新协调者实例从持久化快照恢复状态。
    TaskStore store2;
    store2.restore_snapshot(snap);
    LeasedTaskScheduler sched2(store2);
    sched2.register_worker("w1", 1);
    sched2.register_worker("w2", 1);
    sched2.recover_from_store();

    check(sched2.worker("w1").in_flight == 1, "reconstructed w1 in-flight count");
    check(sched2.finish_task(g1, "recovered-ok", 100), "in-flight task finished after restart");
}

void test_end_to_end_chaos() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 2);
    sched.register_worker("w2", 2);

    auto [t1, ok1] = sched.submit({"job1", "ok", "", 10, 3, 50, 500, 0, 0}, 0);
    auto [t2, ok2] = sched.submit({"job2", "flaky", "", 5, 3, 50, 500, 0, 0}, 0);
    auto [t1_dup, dup_created] = sched.submit({"job1", "dup", "", 10, 3, 50, 500, 0, 0}, 0);
    check(ok1 && ok2 && !dup_created && t1_dup == t1, "dedup verified");

    const auto round1 = sched.tick(0);
    check(round1.size() == 2, "both jobs dispatched");

    // t1 的 worker 假死，t2 临时失败退避。
    LeaseGrant g1;
    LeaseGrant g2;
    for (const auto& g : round1) {
        if (g.task_id == t1) g1 = g;
        else g2 = g;
    }
    sched.set_worker_alive(g1.worker_id, false);
    check(sched.fail_task(g2, true, 10), "t2 transient fail");

    const auto round2 = sched.tick(500);
    check(round2.size() == 2, "t1 reclaimed and t2 retried");
    check(!sched.finish_task(g1, "zombie", 510), "zombie write fenced out");

    for (const auto& g : round2) {
        check(sched.finish_task(g, "clean-ok", 520), "completed cleanly");
    }
    check(store.get(t1).state == TaskState::Succeeded, "t1 ok");
    check(store.get(t2).state == TaskState::Succeeded, "t2 ok");
    check(store.sink().read("job1") == "clean-ok", "sink holds only valid result");
}

}  // namespace archdesign::test
