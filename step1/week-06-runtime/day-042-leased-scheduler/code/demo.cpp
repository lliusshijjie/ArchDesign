// demo.cpp
//
// 演示带租约分布式任务调度器：幂等去重、worker 宕机回收、僵尸 fencing 与 DLQ。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    TaskStore store;
    LeasedTaskScheduler sched(store);
    sched.register_worker("w1", 2);
    sched.register_worker("w2", 2);

    auto [t1, c1] = sched.submit({"billing:2026-12", "run", "", 10, 3, 50, 500, 0, 0}, 0);
    auto [t1_dup, c2] = sched.submit({"billing:2026-12", "run", "", 10, 3, 50, 500, 0, 0}, 0);
    std::cout << "== 1. 幂等提交去重 ==\n"
              << "  first created=" << c1 << " (id=" << t1 << "), dup created=" << c2
              << " (id=" << t1_dup << ")\n\n";

    std::cout << "== 2. Worker 假死 -> 租约过期回收 -> 僵尸提交被 Fencing 拒绝 ==\n";
    const auto g1 = sched.tick(0).front();
    sched.set_worker_alive(g1.worker_id, false);
    const auto g2 = sched.tick(600).front();
    const bool stale_ok = sched.finish_task(g1, "stale-zombie", 610);
    const bool fresh_ok = sched.finish_task(g2, "clean-result", 620);
    std::cout << "  g1 owner=" << g1.worker_id << " token=" << g1.fencing_token
              << ", g2 owner=" << g2.worker_id << " token=" << g2.fencing_token << "\n"
              << "  stale_ok=" << stale_ok << ", fresh_ok=" << fresh_ok
              << ", sink=" << store.sink().read("billing:2026-12").value_or("") << "\n";
}

}  // namespace archdesign::test
