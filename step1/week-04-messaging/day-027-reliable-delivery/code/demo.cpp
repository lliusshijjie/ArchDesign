// demo.cpp
//
// Outbox 原子写、发布崩溃重复、consumer 幂等、ack、DLQ。

#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

namespace {

const char* status_name(ProcessStatus status) {
    switch (status) {
        case ProcessStatus::NoMessage: return "NoMessage";
        case ProcessStatus::Processed: return "Processed";
        case ProcessStatus::Duplicate: return "Duplicate";
        case ProcessStatus::Retry: return "Retry";
        case ProcessStatus::DeadLettered: return "DeadLettered";
    }
    return "Unknown";
}

}  // namespace

void run_demo() {
    Store store;
    Broker broker;
    OutboxPublisher publisher(store, broker);
    Consumer consumer(store, broker, 2);

    std::cout << "== 1. 业务事务 + Outbox ==\n";
    (void)store.create_order("order-1001", 30, "evt-1", "30", kEpoch);
    std::cout << "  orders=" << store.order_count() << "，outbox=" << store.outbox_count()
              << "，unpublished=" << store.unpublished().size() << "\n\n";

    std::cout << "== 2. publish 后崩溃 -> 重复发布 ==\n";
    publisher.crash_after_next_publish();
    try {
        (void)publisher.publish_once();
    } catch (const std::exception& e) {
        std::cout << "  crash: " << e.what() << "，broker pending=" << broker.pending() << "\n";
    }
    std::cout << "  仍 unpublished=" << store.unpublished().size() << "，重发..." << "\n";
    (void)publisher.publish_once();
    std::cout << "  broker pending=" << broker.pending() << "\n\n";

    std::cout << "== 3. consumer 幂等 ==\n";
    for (int i = 0; i < 2; ++i) {
        const ProcessStatus status = consumer.process_next();
        std::cout << "  message " << i + 1 << " -> status="
                  << (status == ProcessStatus::Processed ? "Processed" : "Duplicate")
                  << "，projection=" << store.projection("order-1001") << "\n";
    }
    std::cout << "  processed=" << consumer.processed() << " duplicates=" << consumer.duplicates()
              << " inbox=" << store.inbox_count() << "\n\n";

    std::cout << "== 4. 重试与死信 ==\n";
    broker.publish(Message{"bad-1", "order-1001", "30"});
    consumer.fail_always("bad-1");
    for (int i = 0; i < 3; ++i) {
        std::cout << "  attempt " << i + 1 << " -> " << status_name(consumer.process_next())
                  << "\n";
    }
    std::cout << "  DLQ=" << broker.dead_letters().size() << "\n";
}

}  // namespace archdesign::test
