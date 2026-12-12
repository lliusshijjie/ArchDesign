// bench.cpp
//
// 小基准：Outbox 写入、发布、consumer 处理、重复去重。

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {
using Clock = std::chrono::steady_clock;

std::size_t elapsed_us(Clock::time_point start) {
    return static_cast<std::size_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
}
}  // namespace

void run_bench() {
    constexpr int kOrders = 50'000;
    Store store;
    Broker broker;
    OutboxPublisher publisher(store, broker);
    Consumer consumer(store, broker, 2);

    const auto create_start = Clock::now();
    for (int i = 0; i < kOrders; ++i) {
        (void)store.create_order("o" + std::to_string(i), 10, "m" + std::to_string(i), "10",
                                 kEpoch + i);
    }
    const auto create_us = elapsed_us(create_start);
    std::cout << "== create_order ==\n"
              << "  " << kOrders << " 单：" << create_us << "us；outbox=" << store.outbox_count()
              << "\n\n";

    const auto publish_start = Clock::now();
    const auto published = publisher.publish_once();
    const auto publish_us = elapsed_us(publish_start);
    std::cout << "== publish ==\n"
              << "  " << published << " 条：" << publish_us << "us；broker=" << broker.pending()
              << "\n\n";

    const auto consume_start = Clock::now();
    while (broker.pending() != 0) (void)consumer.process_next();
    const auto consume_us = elapsed_us(consume_start);
    std::cout << "== consume ==\n"
              << "  " << consumer.processed() << " 条：" << consume_us
              << "us；duplicates=" << consumer.duplicates() << "\n\n";

    const auto dup_start = Clock::now();
    for (int i = 0; i < 10'000; ++i) {
        broker.publish(Message{"m" + std::to_string(i), "o" + std::to_string(i), "10"});
    }
    while (broker.pending() != 0) (void)consumer.process_next();
    const auto dup_us = elapsed_us(dup_start);
    std::cout << "== dedup ==\n"
              << "  10k 重复：" << dup_us << "us；duplicates=" << consumer.duplicates() << "\n";
}

}  // namespace archdesign::test
