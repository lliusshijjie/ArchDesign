// demo.cpp
//
// ManagedLedger 滚动、BookKeeper 副本、cursor/ack、tiered offload。

#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    Broker broker(3, ManagedConfig{2, 3, 2});
    broker.create_topic("orders");

    std::cout << "== 1. 发布与 managed ledger 滚动 ==\n";
    for (int i = 0; i < 5; ++i) {
        const Position pos = broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
        std::cout << "  m" << i << " -> (" << pos.ledger << "," << pos.entry << ")\n";
    }
    std::cout << "  ledgers=" << broker.ledger_count("orders")
              << "，local=" << broker.local_ledger_count("orders") << "\n\n";

    std::cout << "== 2. 订阅、ack、重投 ==\n";
    const std::string sub = broker.subscribe("orders");
    const auto first = broker.receive("orders", sub, 3);
    std::cout << "  receive=" << first.size() << "，pending=" << broker.pending_count("orders", sub)
              << "\n";
    (void)broker.ack("orders", sub, first[1].position);
    const auto redelivered = broker.redeliver("orders", sub);
    std::cout << "  ack 中间一条后 redeliver=" << redelivered.size() << "\n\n";

    std::cout << "== 3. bookie 故障，写 quorum 仍成立 ==\n";
    broker.bookkeeper().bookie(0)->set_alive(false);
    const Position p = broker.publish("orders", "after-failure", kEpoch + 10);
    std::cout << "  killed bookie0，publish 成功 -> (" << p.ledger << "," << p.entry << ")\n\n";

    std::cout << "== 4. offload 关闭的 ledger ==\n";
    const std::size_t offloaded = broker.offload("orders");
    std::cout << "  offloaded=" << offloaded << "，local=" << broker.local_ledger_count("orders")
              << "，tiered ledgers=" << broker.tiered().ledger_count() << "\n";
    const auto old = broker.read("orders", Position{0, 1});
    std::cout << "  从 tiered 读 (0,1)=" << (old ? old->payload : "missing") << "\n";
}

}  // namespace archdesign::test
