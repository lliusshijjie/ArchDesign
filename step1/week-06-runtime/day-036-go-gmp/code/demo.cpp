// demo.cpp
//
// 演示 Go GMP：倾斜投递触发 work stealing、sysmon 抢占、syscall handoffp 与 netpoller。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    SchedulerConfig cfg;
    cfg.num_p = 4;
    cfg.preempt_slice_ticks = 5;
    cfg.syscall_retake_ticks = 1;
    GmpScheduler sched(cfg);

    for (int i = 0; i < 24; ++i) {
        Goroutine g;
        g.remaining_work = 7 + (i % 6);
        if (i % 6 == 0) {
            g.syscall_at_work = 2;
            g.syscall_duration = 4;
        } else if (i % 6 == 1) {
            g.io_wait_at_work = 2;
            g.io_wait_duration = 3;
        }
        (void)sched.spawn_with_events(g, 0);  // 刻意全部投递到 P0
    }

    const int ticks = sched.run_until_idle();
    const auto& m = sched.metrics();
    std::cout << "== Day 36 Go GMP Demo ==\n"
              << "  completed=" << m.completed << " in " << ticks << " ticks\n"
              << "  steals=" << m.steals << ", preemptions=" << m.preemptions
              << ", handoffs=" << m.handoffs << ", netpoll_wakes=" << m.netpoll_wakes << "\n"
              << "  max_m_created=" << m.max_m_created
              << ", max_spinning_observed=" << m.max_spinning_observed << "\n";
}

}  // namespace archdesign::test
