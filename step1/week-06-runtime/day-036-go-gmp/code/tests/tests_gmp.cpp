// tests_gmp.cpp
//
// 验证 Go GMP 的 runnext 局部性、溢出、61 次全局队列检查、work stealing、
// spinning M 上限、sysmon 抢占、syscall handoffp 与 netpoller 非阻塞 I/O。

#include "test_support.hpp"

namespace archdesign::test {

void test_spawn_and_run_basic() {
    GmpScheduler sched(SchedulerConfig{2});
    const GId g1 = sched.spawn(3);
    const GId g2 = sched.spawn(2);
    (void)sched.run_until_idle();
    check(sched.goroutine(g1).state == GState::Dead, "g1 completed");
    check(sched.goroutine(g2).state == GState::Dead, "g2 completed");
    check(sched.metrics().completed == 2, "2 completed");
}

void test_runnext_lifo_locality() {
    std::deque<GId> global;
    Processor p(0, 8);
    (void)p.push_local(1, global);
    (void)p.push_local(2, global);
    (void)p.push_local(3, global);
    check(p.pop_local() == 3, "most recent G sits in runnext");
    check(p.pop_local() == 1, "older G popped FIFO from runq");
    check(p.pop_local() == 2, "last G popped");
}

void test_local_queue_overflow_to_global() {
    SchedulerConfig cfg;
    cfg.num_p = 1;
    cfg.local_q_cap = 4;
    GmpScheduler sched(cfg);
    for (int i = 0; i < 8; ++i) (void)sched.spawn(1, 0);
    check(sched.metrics().overflow_spills > 0, "overflow spilled half to globrunq");
    check(sched.global_queue_size() > 0, "globrunq populated");
    (void)sched.run_until_idle();
    check(sched.metrics().completed == 8, "all 8 completed");
}

void test_global_queue_fairness_61() {
    SchedulerConfig cfg;
    cfg.num_p = 1;
    cfg.local_q_cap = 4;
    cfg.global_check_interval = 4;
    GmpScheduler sched(cfg);
    for (int i = 0; i < 12; ++i) (void)sched.spawn(1, 0);
    (void)sched.run_until_idle();
    check(sched.metrics().global_checks >= 1, "periodic global queue check prevented starvation");
    check(sched.metrics().completed == 12, "all completed");
}

void test_work_stealing_balances_load() {
    SchedulerConfig cfg;
    cfg.num_p = 4;
    cfg.local_q_cap = 64;
    GmpScheduler sched(cfg);
    // 全部投递到 P0，P1-P3 必须通过窃取分担。
    for (int i = 0; i < 20; ++i) (void)sched.spawn(3, 0);
    (void)sched.run_until_idle();
    check(sched.metrics().steals > 0, "idle Ps stole work from P0");
    check(sched.metrics().completed == 20, "all 20 finished");
}

void test_spinning_m_cap() {
    SchedulerConfig cfg;
    cfg.num_p = 6;
    cfg.max_spinning_ratio = 2;  // 上限 3 个 spinning M
    GmpScheduler sched(cfg);
    check(sched.max_spinning_limit() == 3, "spinning limit = P/2");
    sched.tick();  // 所有 P 空闲并尝试 steal
    check(sched.metrics().max_spinning_observed <= 3, "spinning Ms capped at P/2");
}

void test_sysmon_preempts_cpu_hog() {
    SchedulerConfig cfg;
    cfg.num_p = 1;
    cfg.preempt_slice_ticks = 4;
    GmpScheduler sched(cfg);
    const GId hog = sched.spawn(15, 0);
    (void)sched.run_until_idle();
    check(sched.goroutine(hog).preempt_count >= 2, "CPU hog preempted multiple times");
    check(sched.metrics().preemptions >= 2, "preemption metric incremented");
}

void test_preempted_g_resumes_and_finishes() {
    SchedulerConfig cfg;
    cfg.num_p = 1;
    cfg.preempt_slice_ticks = 3;
    GmpScheduler sched(cfg);
    const GId hog = sched.spawn(9, 0);
    const GId short_g = sched.spawn(2, 0);
    (void)sched.run_until_idle();
    check(sched.goroutine(hog).state == GState::Dead, "hog finished");
    check(sched.goroutine(short_g).state == GState::Dead, "short_g finished");
    check(sched.goroutine(short_g).finish_tick < sched.goroutine(hog).finish_tick,
          "short_g ran before hog finished");
}

void test_syscall_handoffp_keeps_p_busy() {
    SchedulerConfig cfg;
    cfg.num_p = 1;
    cfg.syscall_retake_ticks = 1;
    GmpScheduler sched(cfg);

    Goroutine blocker;
    blocker.remaining_work = 4;
    blocker.syscall_at_work = 1;
    blocker.syscall_duration = 10;
    const GId b = sched.spawn_with_events(blocker, 0);
    const GId other = sched.spawn(2, 0);
    // 让 blocker 先跑（放在 runnext）。
    (void)b;
    (void)sched.run_until_idle();
    check(sched.metrics().handoffs >= 1, "sysmon handed off P from blocked M");
    check(sched.goroutine(other).state == GState::Dead, "other G ran during syscall");
    check(sched.goroutine(b).state == GState::Dead, "blocked G finished after syscall");
}

void test_syscall_return_requeues_g() {
    SchedulerConfig cfg;
    cfg.num_p = 2;
    cfg.syscall_retake_ticks = 1;
    GmpScheduler sched(cfg);

    Goroutine g;
    g.remaining_work = 5;
    g.syscall_at_work = 2;
    g.syscall_duration = 4;
    const GId gid = sched.spawn_with_events(g, 0);
    (void)sched.run_until_idle();
    check(sched.goroutine(gid).state == GState::Dead, "G resumed after syscall");
    check(sched.goroutine(gid).executed_work == 5, "all work completed");
}

void test_netpoller_nonblocking_io() {
    SchedulerConfig cfg;
    cfg.num_p = 1;
    GmpScheduler sched(cfg);
    const int initial_ms = sched.m_count();

    Goroutine io_g;
    io_g.remaining_work = 3;
    io_g.io_wait_at_work = 1;
    io_g.io_wait_duration = 5;
    const GId gid = sched.spawn_with_events(io_g, 0);
    (void)sched.run_until_idle();

    check(sched.metrics().netpoll_wakes == 1, "netpoller woke I/O goroutine");
    check(sched.m_count() == initial_ms, "netpoll wait created zero extra OS threads");
    check(sched.goroutine(gid).state == GState::Dead, "I/O G finished");
}

void test_m_count_grows_on_blocking_syscalls() {
    SchedulerConfig cfg;
    cfg.num_p = 2;
    cfg.syscall_retake_ticks = 1;
    GmpScheduler sched(cfg);
    const int initial_ms = sched.m_count();

    for (int i = 0; i < 3; ++i) {
        Goroutine g;
        g.remaining_work = 3;
        g.syscall_at_work = 1;
        g.syscall_duration = 6;
        (void)sched.spawn_with_events(g, i % 2);
    }
    (void)sched.run_until_idle();
    check(sched.m_count() > initial_ms, "blocking syscalls triggered new M creation");
    check(sched.metrics().completed == 3, "all 3 finished");
}

void test_metrics_track_steals_and_preemptions() {
    SchedulerConfig cfg;
    cfg.num_p = 4;
    cfg.preempt_slice_ticks = 3;
    GmpScheduler sched(cfg);
    for (int i = 0; i < 16; ++i) (void)sched.spawn(8, 0);
    (void)sched.run_until_idle();
    check(sched.metrics().steals > 0, "steals recorded");
    check(sched.metrics().preemptions > 0, "preemptions recorded");
}

void test_end_to_end() {
    SchedulerConfig cfg;
    cfg.num_p = 4;
    cfg.local_q_cap = 8;
    cfg.preempt_slice_ticks = 5;
    cfg.syscall_retake_ticks = 1;
    GmpScheduler sched(cfg);

    for (int i = 0; i < 20; ++i) {
        Goroutine g;
        g.remaining_work = 6 + (i % 5);
        if (i % 4 == 0) {
            g.syscall_at_work = 2;
            g.syscall_duration = 4;
        } else if (i % 4 == 1) {
            g.io_wait_at_work = 1;
            g.io_wait_duration = 3;
        }
        (void)sched.spawn_with_events(g, 0);
    }
    (void)sched.run_until_idle();
    check(sched.metrics().completed == 20, "all mixed goroutines finished");
    check(sched.metrics().steals > 0, "work stealing active");
    check(sched.metrics().handoffs > 0, "syscall handoff active");
    check(sched.metrics().netpoll_wakes > 0, "netpoller active");
}

}  // namespace archdesign::test
