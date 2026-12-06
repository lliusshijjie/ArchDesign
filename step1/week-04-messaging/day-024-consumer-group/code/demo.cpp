// demo.cpp
//
// Join/Sync、range/cooperative 分配、generation fencing、offset commit、session timeout。

#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    std::cout << "== 1. range 分配 ==\n";
    const auto range = assign_range({"c1", "c2", "c3"}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    for (const auto& [member, parts] : range) {
        std::cout << "  " << member << ": ";
        for (Partition p : parts) std::cout << p << " ";
        std::cout << "\n";
    }

    std::cout << "\n== 2. Join / Sync ==\n";
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets, 10'000);
    (void)group.join("c1", {"orders"}, kEpoch);
    const auto second = group.join("c2", {"orders"}, kEpoch);
    std::cout << "  generation=" << second.generation << " leader=" << second.leader
              << " members=" << second.members.size() << "\n";

    const Assignment assignment{{"c1", {0, 1, 2}}, {"c2", {3, 4, 5}}};
    (void)group.sync("c1", group.generation(), assignment, kEpoch);
    const auto c2 = group.sync("c2", group.generation(), std::nullopt, kEpoch);
    std::cout << "  c2 assignment: ";
    for (Partition p : c2.assignment) std::cout << p << " ";
    std::cout << "\n";

    std::cout << "\n== 3. commit / generation fencing ==\n";
    const Generation old = group.generation();
    group.commit("c1", old, {{0, 100}, {1, 101}}, kEpoch);
    std::cout << "  committed offset(0)=" << *group.fetch(0) << "\n";
    (void)group.join("c3", {"orders"}, kEpoch);
    try {
        group.commit("c1", old, {{0, 200}}, kEpoch);
    } catch (const std::exception& e) {
        std::cout << "  old generation commit rejected: " << e.what() << "\n";
    }

    std::cout << "\n== 4. cooperative：只撤销迁移的分区 ==\n";
    const Assignment before{{"c1", {0, 1, 2}}, {"c2", {3, 4, 5}}};
    const auto plan = assign_cooperative(before, {"c1", "c2", "c3"}, {0, 1, 2, 3, 4, 5});
    std::cout << "  revoked keys=" << plan.revoked.size() << "（c1/c2 保留原分区）\n";

    std::cout << "\n== 5. heartbeat / session timeout ==\n";
    (void)group.heartbeat("c1", kEpoch + 15'000);
    (void)group.heartbeat("c2", kEpoch + 15'000);
    const auto expired = group.expire(kEpoch + 16'000);
    std::cout << "  expired members=" << expired << "，remaining=" << group.members().size()
              << "\n";
}

}  // namespace archdesign::test
