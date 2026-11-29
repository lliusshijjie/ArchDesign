// demo.cpp
//
// XADD -> XREADGROUP -> PEL -> XACK -> 消费者崩溃 -> XAUTOCLAIM 的完整故事。

#include <iomanip>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    Broker broker;
    const Id a = broker.xadd(fields({{"order", "1001"}, {"amount", "30"}}), std::nullopt, 0, kEpoch);
    const Id b = broker.xadd(fields({{"order", "1002"}, {"amount", "50"}}), std::nullopt, 0, kEpoch);
    const Id c = broker.xadd(fields({{"order", "1003"}, {"amount", "80"}}), std::nullopt, 0, kEpoch);
    std::cout << "== 1. XADD ==\n"
              << "  " << id_to_string(a) << " / " << id_to_string(b) << " / " << id_to_string(c)
              << "\n\n";

    broker.create_group("orders", Id{0, 0});
    const auto first = broker.xreadgroup("orders", "worker-1", 2, kEpoch, false);
    std::cout << "== 2. XREADGROUP worker-1 ==\n"
              << "  读到 " << first.size() << " 条；PEL=" << broker.xpending("orders").count
              << "；c1 pending=" << broker.xpending("orders").consumers["worker-1"] << "\n\n";

    broker.xack("orders", {a});
    std::cout << "== 3. XACK a ==\n"
              << "  PEL=" << broker.xpending("orders").count << "（a 已签收，b 仍在）\n\n";

    std::cout << "== 4. worker-1 崩溃，worker-2 XAUTOCLAIM ==\n";
    const ClaimResult claimed = broker.xautoclaim("orders", "worker-2", 500, Id{0, 0}, 10,
                                                 kEpoch + 1000, false);
    std::cout << "  claimed=" << claimed.claimed.size() << "，old owner 的 b 被接手；"
              << "delivery_count=" << claimed.claimed[0].second.delivery_count << "\n";
    std::cout << "  PEL 现在归 worker-2=" << broker.xpending("orders").consumers["worker-2"]
              << "\n\n";

    std::cout << "== 5. XDEL 之后的僵尸 PEL ==\n";
    broker.xdel(b);
    std::cout << "  XDEL b 后 PEL 仍=" << broker.xpending("orders").count
              << "（XDEL 不动 PEL）\n";
    const ClaimResult cleaned = broker.xautoclaim("orders", "worker-2", 0, Id{0, 0}, 10,
                                                 kEpoch + 2000, false);
    std::cout << "  XAUTOCLAIM 清掉 deleted=" << cleaned.deleted.size()
              << "，PEL=" << broker.xpending("orders").count << "\n";
}

}  // namespace archdesign::test
