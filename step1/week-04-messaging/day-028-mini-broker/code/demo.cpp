// demo.cpp
//
// Mini Broker：produce -> segment -> fetch -> ack -> redelivery -> retention。

#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {

std::string payload(int i) {
    std::string out = "v" + std::to_string(i);
    while (out.size() < 40) out.push_back('x');
    return out;
}

}  // namespace

void run_demo() {
    Broker broker(1, PartitionConfig{100, 32, 0});
    std::cout << "== 1. produce ==\n";
    for (int i = 0; i < 6; ++i) {
        const auto result = broker.produce("orders", "k", "v" + std::to_string(i), kEpoch + i);
        std::cout << "  offset=" << result.offset << " partition=" << result.partition << "\n";
    }
    std::cout << "  segments=" << broker.log("orders", 0).segment_count()
              << "，bytes=" << broker.log("orders", 0).total_bytes() << "\n\n";

    std::cout << "== 2. fetch / ack / redeliver ==\n";
    const auto first = broker.fetch("orders", "g", 0, 3);
    std::cout << "  fetch=" << first.size() << "，pending=" << broker.pending("orders", "g", 0)
              << "\n";
    (void)broker.ack("orders", "g", 0, first[0].offset);
    const auto redelivered = broker.redeliver("orders", "g", 0);
    std::cout << "  ack offset0 后 redeliver=" << redelivered.size()
              << "，committed=" << broker.committed("orders", "g", 0) << "\n\n";

    std::cout << "== 3. 独立 group ==\n";
    const auto other = broker.fetch("orders", "g2", 0, 6);
    std::cout << "  g2 fetch=" << other.size() << "，g committed="
              << broker.committed("orders", "g", 0) << "，g2 committed="
              << broker.committed("orders", "g2", 0) << "\n\n";

    std::cout << "== 4. retention ==\n";
    Broker tight(1, PartitionConfig{80, 32, 100});
    for (int i = 0; i < 20; ++i) (void)tight.produce("orders", "k", payload(i), kEpoch);
    std::cout << "  20 条后 earliest=" << tight.earliest("orders", 0)
              << "，records=" << tight.record_count("orders", 0) << "\n";
}

}  // namespace archdesign::test
