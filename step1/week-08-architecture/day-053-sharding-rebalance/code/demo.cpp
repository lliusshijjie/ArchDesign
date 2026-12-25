// demo.cpp
//
// Day 53 分片与再平衡演示。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ConsistentHashRing ring(128);
    for (int i = 0; i < 4; ++i) ring.add_node("node-" + std::to_string(i));

    constexpr int kKeys = 10000;
    std::vector<std::string> before(kKeys);
    for (int i = 0; i < kKeys; ++i) before[i] = ring.locate("k" + std::to_string(i));

    ring.add_node("node-4");
    int moved = 0;
    for (int i = 0; i < kKeys; ++i) {
        if (ring.locate("k" + std::to_string(i)) != before[i]) ++moved;
    }
    std::cout << "[consistent-hash] 4->5 nodes moved " << moved << "/" << kKeys << " keys ("
              << (100.0 * moved / kKeys) << "%)\n";

    SlotRouter router(256);
    router.assign_balanced({"s0", "s1", "s2", "s3"});
    auto plan = router.plan_rebalance({"s0", "s1", "s2", "s3", "s4"});
    std::cout << "[slot-router] rebalance plan moves " << plan.size() << " / 256 slots\n";
}

}  // namespace archdesign::test
