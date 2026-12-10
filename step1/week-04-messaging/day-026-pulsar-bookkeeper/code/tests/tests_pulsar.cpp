// tests_pulsar.cpp
//
// Bookie 复制、ledger quorum、managed ledger 滚动、cursor/ack、tiered storage。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_bookie() {
    Bookie bookie;
    check(bookie.append(0, 0, "a"), "append first");
    check(bookie.append(0, 1, "b"), "append second");
    check(bookie.read(0, 1) == "b", "read");
    check(!bookie.append(0, 3, "gap"), "entry id must be contiguous");
    bookie.set_alive(false);
    check(!bookie.append(0, 2, "c"), "dead bookie rejects write");
    check(!bookie.read(0, 0).has_value(), "dead bookie rejects read");
}

void test_ledger_quorum() {
    BookKeeper bookkeeper(3);
    auto ledger = bookkeeper.create_ledger(3, 2);
    bookkeeper.bookie(0)->set_alive(false);
    ledger->append("one");
    check(ledger->entry_count() == 1, "quorum 2 of 3 succeeds");
    check(ledger->read(0) == "one", "read from surviving replica");
}

void test_ledger_failure() {
    BookKeeper bookkeeper(3);
    auto ledger = bookkeeper.create_ledger(3, 2);
    bookkeeper.bookie(0)->set_alive(false);
    bookkeeper.bookie(1)->set_alive(false);
    expect_throw([&] { ledger->append("lost"); }, "quorum", "two dead bookies fail");
    check(ledger->entry_count() == 0, "failed append does not advance");
}

void test_ledger_failover() {
    BookKeeper bookkeeper(3);
    auto ledger = bookkeeper.create_ledger(3, 2);
    ledger->append("value");
    bookkeeper.bookie(0)->set_alive(false);
    check(ledger->read(0) == "value", "read falls back to another replica");
}

void test_managed_roll() {
    Broker broker(3, ManagedConfig{2, 3, 2});
    broker.create_topic("orders");
    for (int i = 0; i < 5; ++i) {
        (void)broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
    }
    check(broker.ledger_count("orders") == 3, "five entries / max two -> three ledgers");
    check(broker.local_ledger_count("orders") == 3, "all ledgers local before offload");
}

void test_position_read() {
    Broker broker(3, ManagedConfig{2, 3, 2});
    broker.create_topic("orders");
    for (int i = 0; i < 5; ++i) {
        (void)broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
    }
    const auto first = broker.read("orders", Position{0, 0});
    check(first.has_value() && first->payload == "m0", "read ledger 0 entry 0");
    const auto cross = broker.read("orders", Position{2, 0});
    check(cross.has_value() && cross->payload == "m4", "read across ledger boundary");
}

void test_publish_receive() {
    Broker broker;
    broker.create_topic("orders");
    const std::string sub = broker.subscribe("orders");
    for (int i = 0; i < 3; ++i) {
        (void)broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
    }
    const auto first = broker.receive("orders", sub, 2);
    check(first.size() == 2 && first[0].payload == "m0", "receive first two");
    check(broker.pending_count("orders", sub) == 2, "two pending");
    const auto second = broker.receive("orders", sub, 2);
    check(second.size() == 1 && second[0].payload == "m2", "receive remaining");
}

void test_ack() {
    Broker broker;
    broker.create_topic("orders");
    const std::string sub = broker.subscribe("orders");
    (void)broker.publish("orders", "m0", kEpoch);
    (void)broker.publish("orders", "m1", kEpoch);
    const auto entries = broker.receive("orders", sub, 2);
    check(broker.ack("orders", sub, entries[0].position), "ack first");
    check(!broker.ack("orders", sub, entries[0].position), "double ack false");
    check(broker.pending_count("orders", sub) == 1, "one pending");
    check(broker.ack("orders", sub, entries[1].position), "ack second");
    check(broker.pending_count("orders", sub) == 0, "no pending");
}

void test_redeliver() {
    Broker broker;
    broker.create_topic("orders");
    const std::string sub = broker.subscribe("orders");
    for (int i = 0; i < 3; ++i) (void)broker.publish("orders", "m" + std::to_string(i), kEpoch);
    const auto entries = broker.receive("orders", sub, 3);
    check(broker.ack("orders", sub, entries[1].position), "ack middle");
    const auto redelivered = broker.redeliver("orders", sub);
    check(redelivered.size() == 2, "two unacked");
    check(redelivered[0].payload == "m0" && redelivered[1].payload == "m2",
          "redelivery preserves positions");
}

void test_independent_cursors() {
    Broker broker;
    broker.create_topic("orders");
    const std::string a = broker.subscribe("orders");
    const std::string b = broker.subscribe("orders");
    (void)broker.publish("orders", "m0", kEpoch);
    (void)broker.publish("orders", "m1", kEpoch);
    check(broker.receive("orders", a, 1).size() == 1, "cursor a read");
    check(broker.receive("orders", b, 2).size() == 2, "cursor b reads independently");
    check(broker.pending_count("orders", a) == 1, "a pending");
    check(broker.pending_count("orders", b) == 2, "b pending");
}

void test_tiered_offload() {
    Broker broker(3, ManagedConfig{2, 3, 2});
    broker.create_topic("orders");
    for (int i = 0; i < 5; ++i) {
        (void)broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
    }
    check(broker.offload("orders") == 2, "two closed ledgers offloaded");
    check(broker.local_ledger_count("orders") == 1, "only current ledger local");
    check(broker.tiered().ledger_count() == 2, "two objects");
    check(broker.tiered().bytes() > 0, "tiered bytes");
}

void test_tiered_read() {
    Broker broker(3, ManagedConfig{2, 3, 2});
    broker.create_topic("orders");
    for (int i = 0; i < 5; ++i) {
        (void)broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
    }
    (void)broker.offload("orders");
    const auto old = broker.read("orders", Position{0, 1});
    check(old.has_value() && old->payload == "m1", "read offloaded position");
    const auto current = broker.read("orders", Position{2, 0});
    check(current.has_value() && current->payload == "m4", "read current ledger");
}

void test_read_from() {
    Broker broker(3, ManagedConfig{2, 3, 2});
    broker.create_topic("orders");
    for (int i = 0; i < 5; ++i) {
        (void)broker.publish("orders", "m" + std::to_string(i), kEpoch + i);
    }
    const auto all = broker.read_from("orders", Position{0, 0}, 10);
    check(all.size() == 5, "read all across ledgers");
    const auto tail = broker.read_from("orders", Position{1, 1}, 2);
    check(tail.size() == 2, "read from middle");
    check(tail[0].payload == "m3" && tail[1].payload == "m4", "positions ordered");
}

void test_multi_topic() {
    Broker broker;
    broker.create_topic("orders");
    broker.create_topic("payments");
    const std::string orders = broker.subscribe("orders");
    const std::string payments = broker.subscribe("payments");
    (void)broker.publish("orders", "o1", kEpoch);
    (void)broker.publish("payments", "p1", kEpoch);
    check(broker.receive("orders", orders, 10).size() == 1, "orders cursor");
    check(broker.receive("payments", payments, 10).size() == 1, "payments cursor");
    check(broker.ledger_count("orders") == 1, "orders ledger");
    check(broker.ledger_count("payments") == 1, "payments ledger");
}

}  // namespace archdesign::test
