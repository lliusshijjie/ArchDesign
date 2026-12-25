// demo.cpp
//
// 演示 Filter/Score、乐观并发冲突回滚与抢占低优先级 Pod。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ClusterCache cache;
    Node n1;
    n1.name = "node-a";
    n1.zone = "zone-a";
    n1.allocatable = {1000, 1000};
    Node n2;
    n2.name = "node-b";
    n2.zone = "zone-b";
    n2.allocatable = {1000, 1000};
    cache.add_node(n1);
    cache.add_node(n2);

    KubeScheduler sched(cache);
    std::cout << "== 1. 乐观并发冲突检测与回滚 ==\n";
    cache.mutate_server_directly("node-a", {900, 900});
    sched.enqueue(Pod{"api-1", 10, {500, 500}, {}, {}, "api", "", ""});
    const auto r1 = sched.schedule_one();
    const auto r2 = sched.schedule_one();
    std::cout << "  attempt1: conflict=" << (r1->status == ScheduleStatus::ConflictRetried)
              << ", attempt2: node=" << r2->node_name << "\n\n";

    std::cout << "== 2. 优先级抢占（Preemption） ==\n";
    sched.enqueue(Pod{"batch-low", 1, {500, 500}, {}, {}, "batch", "", ""});
    (void)sched.schedule_one();
    sched.enqueue(Pod{"prod-critical", 100, {500, 500}, {}, {}, "prod", "", ""});
    const auto r3 = sched.schedule_one();
    std::cout << "  prod-critical -> node=" << r3->node_name
              << ", evicted=" << (r3->evicted_pods.empty() ? "none" : r3->evicted_pods.front())
              << "\n";
}

}  // namespace archdesign::test
