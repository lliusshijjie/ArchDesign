// demo.cpp
//
// 演示 PriorityShed、CoDel standing queue 丢弃与 Vegas 自适应限流收缩。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. PriorityShed 保关键业务 ==\n";
    SheddingQueue pq(2, DropPolicy::PriorityShed);
    (void)pq.enqueue({1, Priority::BestEffort, 0, 0});
    (void)pq.enqueue({2, Priority::Normal, 0, 0});
    (void)pq.enqueue({3, Priority::Critical, 0, 0});
    std::cout << "  kept ids: " << pq.dequeue(0)->id << ", " << pq.dequeue(0)->id
              << " (dropped=" << pq.dropped_overflow() << ")\n\n";

    std::cout << "== 2. CoDel 识别持续排队 ==\n";
    CoDelQueue codel({20, 100});
    codel.enqueue({1, Priority::Normal, 0, 0});
    codel.enqueue({2, Priority::Normal, 0, 0});
    codel.enqueue({3, Priority::Normal, 0, 0});
    (void)codel.dequeue(30);
    const auto kept = codel.dequeue(140);
    std::cout << "  dropping=" << codel.is_dropping() << ", dropped=" << codel.dropped_count()
              << ", served_id=" << kept->id << "\n\n";

    std::cout << "== 3. Vegas 自适应并发限制 ==\n";
    VegasLimiter vegas({10.0, 2.0, 50.0, 2.0, 4.0});
    (void)vegas.try_acquire();
    vegas.on_complete(10);
    std::cout << "  initial limit after healthy RTT(10ms): " << vegas.limit() << "\n";
    for (int i = 0; i < 6; ++i) {
        (void)vegas.try_acquire();
        vegas.on_complete(60);
    }
    std::cout << "  limit after queueing RTT(60ms)       : " << vegas.limit() << "\n";
}

}  // namespace archdesign::test
