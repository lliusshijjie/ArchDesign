// tests_delivery.cpp
//
// Outbox 原子性、发布崩溃、consumer 幂等、ack、重试、死信、顺序。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_outbox_atomic() {
    Store store;
    check(store.create_order("o1", 30, "m1", "30", kEpoch), "create order");
    check(store.order_count() == 1, "order written");
    check(store.outbox_count() == 1, "outbox written");
    check(store.unpublished().size() == 1, "outbox unpublished");
    check(store.order_amount("o1") == 30, "order amount");
    check(store.projection("o1") == 0, "projection not applied");
}

void test_outbox_publish() {
    Store store;
    Broker broker;
    OutboxPublisher publisher(store, broker);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    check(publisher.publish_once() == 1, "one published");
    check(store.unpublished().empty(), "outbox marked");
    check(store.published_count() == 1, "published count");
    check(broker.pending() == 1, "broker has message");
}

void test_outbox_crash_duplicate() {
    Store store;
    Broker broker;
    OutboxPublisher publisher(store, broker);
    Consumer consumer(store, broker, 2);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);

    publisher.crash_after_next_publish();
    expect_throw([&] { (void)publisher.publish_once(); }, "crashed", "publisher crash");
    check(store.unpublished().size() == 1, "not marked after crash");
    check(broker.pending() == 1, "first message published");
    (void)publisher.publish_once();
    check(broker.pending() == 2, "duplicate published");

    check(consumer.process_next() == ProcessStatus::Processed, "first applied");
    check(consumer.process_next() == ProcessStatus::Duplicate, "second deduped");
    check(store.projection("o1") == 30, "effect exactly once");
    check(store.inbox_count() == 1, "one inbox row");
}

void test_consumer_apply() {
    Store store;
    Broker broker;
    OutboxPublisher publisher(store, broker);
    Consumer consumer(store, broker);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    (void)publisher.publish_once();
    check(consumer.process_next() == ProcessStatus::Processed, "applied");
    check(store.projection("o1") == 30, "projection updated");
}

void test_consumer_duplicate() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    broker.publish(Message{"m1", "o1", "30"});
    broker.publish(Message{"m1", "o1", "30"});
    check(consumer.process_next() == ProcessStatus::Processed, "first");
    check(consumer.process_next() == ProcessStatus::Duplicate, "second");
    check(store.projection("o1") == 30, "effect once");
    check(consumer.duplicates() == 1, "duplicate metric");
}

void test_consumer_ack() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    broker.publish(Message{"m1", "o1", "30"});
    (void)consumer.process_next();
    check(broker.pending() == 0, "message acked");
    check(broker.acked() == 1, "ack metric");
}

void test_transient_retry() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker, 2);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    broker.publish(Message{"m1", "o1", "30"});
    consumer.fail_next();
    check(consumer.process_next() == ProcessStatus::Retry, "transient failure");
    check(broker.pending() == 1, "not acked");
    check(consumer.process_next() == ProcessStatus::Processed, "retry succeeds");
    check(consumer.retries() == 1, "retry metric");
}

void test_poison_dlq() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker, 1);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    broker.publish(Message{"m1", "o1", "30"});
    consumer.fail_always("m1");
    check(consumer.process_next() == ProcessStatus::Retry, "first retry");
    check(consumer.process_next() == ProcessStatus::DeadLettered, "exhausted -> DLQ");
    check(broker.dead_letters().size() == 1, "dead letter stored");
    check(consumer.dead_letters() == 1, "DLQ metric");
    check(store.projection("o1") == 0, "no effect");
}

void test_crash_after_apply() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker, 2);
    (void)store.create_order("o1", 30, "m1", "30", kEpoch);
    broker.publish(Message{"m1", "o1", "30"});
    consumer.crash_after_next_apply();
    check(consumer.process_next() == ProcessStatus::Retry, "crash before ack");
    check(broker.pending() == 1, "message remains");
    check(store.projection("o1") == 30, "effect already applied");
    check(consumer.process_next() == ProcessStatus::Duplicate, "redelivery deduped");
    check(store.projection("o1") == 30, "effect still once");
    check(store.applied_ids().size() == 1, "one idempotency record");
}

void test_ordering() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker);
    (void)store.create_order("o1", 10, "m1", "1", kEpoch);
    broker.publish(Message{"m1", "o1", "1"});
    broker.publish(Message{"m2", "o1", "2"});
    broker.publish(Message{"m3", "o1", "3"});
    for (int i = 0; i < 3; ++i) (void)consumer.process_next();
    check(store.projection("o1") == 6, "all applied");
    check(store.applied_ids() == (std::vector<std::string>{"m1", "m2", "m3"}), "order kept");
}

void test_inbox_window() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker);
    (void)store.create_order("o1", 10, "m1", "10", kEpoch);
    broker.publish(Message{"m1", "o1", "10"});
    broker.publish(Message{"m1", "o1", "10"});
    (void)consumer.process_next();
    (void)consumer.process_next();
    check(store.inbox_count() == 1, "dedup key retained");
    check(store.applied_ids().size() == 1, "only one effect");
}

void test_metrics() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker, 1);
    (void)store.create_order("o1", 10, "m1", "10", kEpoch);
    (void)store.create_order("o2", 20, "m2", "20", kEpoch);
    broker.publish(Message{"m1", "o1", "10"});
    broker.publish(Message{"m1", "o1", "10"});
    broker.publish(Message{"m2", "o2", "20"});
    while (broker.pending() != 0) (void)consumer.process_next();
    check(consumer.processed() == 2, "two unique processed");
    check(consumer.duplicates() == 1, "one duplicate");
    check(consumer.dead_letters() == 0, "no DLQ");
}

void test_multi_order() {
    Store store;
    Broker broker;
    OutboxPublisher publisher(store, broker);
    Consumer consumer(store, broker);
    (void)store.create_order("o1", 10, "m1", "10", kEpoch);
    (void)store.create_order("o2", 20, "m2", "20", kEpoch);
    (void)publisher.publish_once();
    (void)consumer.process_next();
    (void)consumer.process_next();
    check(store.projection("o1") == 10, "order 1 projection");
    check(store.projection("o2") == 20, "order 2 projection");
}

void test_missing_order_dlq() {
    Store store;
    Broker broker;
    Consumer consumer(store, broker, 0);
    broker.publish(Message{"m1", "missing", "10"});
    check(consumer.process_next() == ProcessStatus::DeadLettered, "missing order -> DLQ");
    check(broker.dead_letters().size() == 1, "dead letter");
    check(store.projection("missing") == 0, "no effect");
}

}  // namespace archdesign::test
