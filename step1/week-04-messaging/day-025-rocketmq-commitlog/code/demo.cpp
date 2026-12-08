// demo.cpp
//
// CommitLog -> ConsumeQueue -> pull、事务半消息、延迟消息、IndexFile。

#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    Broker broker;
    std::cout << "== 1. CommitLog 统一追加 ==\n";
    for (int i = 0; i < 3; ++i) {
        const Offset offset = broker.put("orders", i % 2, "order-" + std::to_string(1001 + i), "A",
                                         "body-" + std::to_string(i), kEpoch + i);
        std::cout << "  commitlog offset=" << offset << " -> queue=" << (i % 2)
                  << " CQ size=" << broker.consumequeue_size("orders", i % 2) << "\n";
    }
    std::cout << "  commitlog bytes=" << broker.commitlog_bytes()
              << "，CQ total=" << broker.consumequeue_total() << "\n\n";

    std::cout << "== 2. 消费：CQ -> CommitLog ==\n";
    const auto pulled = broker.pull("orders", 0, 0, 10);
    for (const auto& message : pulled) {
        std::cout << "  queue=0 queue_offset=" << message.queue_offset << " body=" << message.body
                  << "\n";
    }

    std::cout << "\n== 3. 事务半消息 ==\n";
    const Offset half = broker.put_prepared("orders", 0, "tx-1", "A", "half", kEpoch + 10);
    std::cout << "  half offset=" << half << "，CQ=" << broker.consumequeue_size("orders", 0)
              << "（不可见）\n";
    (void)broker.commit(half, kEpoch + 11);
    std::cout << "  commit 后 CQ=" << broker.consumequeue_size("orders", 0) << "\n";

    const Offset rollback = broker.put_prepared("orders", 0, "tx-2", "A", "half", kEpoch + 12);
    (void)broker.rollback(rollback);
    std::cout << "  rollback 后 query(tx-2)=" << broker.query("tx-2").size() << "\n\n";

    std::cout << "== 4. 延迟消息 ==\n";
    (void)broker.put_delayed("orders", 1, "delay-1", "A", "later", kEpoch + 20, kEpoch + 120);
    std::cout << "  now CQ=" << broker.consumequeue_size("orders", 1)
              << "，advance(+100)=" << broker.advance(kEpoch + 120)
              << "，after CQ=" << broker.consumequeue_size("orders", 1) << "\n\n";

    std::cout << "== 5. IndexFile 按 key 查 ==\n";
    const auto found = broker.query("order-1001");
    std::cout << "  order-1001 命中 " << found.size() << " 条\n";
}

}  // namespace archdesign::test
