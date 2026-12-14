// tests_broker.cpp
//
// Mini Broker：segment、offset、consumer group、ack、retention、端到端。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {

std::string payload(int i, std::size_t size = 40) {
    std::string out = "v" + std::to_string(i);
    while (out.size() < size) out.push_back('x');
    return out;
}

}  // namespace

void test_partition_for() {
    Broker broker(4);
    const auto a = broker.produce("orders", "key-1", "a", kEpoch);
    const auto b = broker.produce("orders", "key-1", "b", kEpoch);
    check(a.partition == b.partition, "same key -> same partition");
    check(a.offset == 0 && b.offset == 1, "per-partition offsets");
}

void test_produce_offsets() {
    Broker broker(1);
    for (int i = 0; i < 3; ++i) {
        const auto result = broker.produce("orders", "k", "v" + std::to_string(i), kEpoch);
        check(result.offset == i, "offset increments");
    }
    check(broker.next_offset("orders", 0) == 3, "next offset");
    check(broker.record_count("orders", 0) == 3, "record count");
}

void test_segment_roll() {
    PartitionLog log(PartitionConfig{100, 32, 0});
    for (int i = 0; i < 4; ++i) (void)log.append("k", payload(i), kEpoch);
    check(log.segment_count() > 1, "segment rolls");
    check(log.next_offset() == 4, "offsets continuous");
}

void test_segment_index() {
    Segment segment(0, 30);
    for (int i = 0; i < 5; ++i) (void)segment.append(Record{-1, "k", payload(i), kEpoch});
    check(!segment.index_entries().empty(), "sparse index built");
    const auto lookup = segment.index_lookup(2);
    check(lookup.has_value() && lookup->offset <= 2, "index floor lookup");
    check(segment.read(2, 10)[0].offset == 2, "indexed read");
}

void test_log_read() {
    PartitionLog log(PartitionConfig{1000, 32, 0});
    for (int i = 0; i < 5; ++i) (void)log.append("k", payload(i), kEpoch);
    const auto records = log.read(2, 2);
    check(records.size() == 2, "range read");
    check(records[0].offset == 2 && records[1].offset == 3, "offset order");
    check(log.read(5, 10).empty(), "read past end");
}

void test_fetch_ack() {
    Broker broker(1);
    for (int i = 0; i < 3; ++i) (void)broker.produce("orders", "k", payload(i), kEpoch);
    const auto first = broker.fetch("orders", "g", 0, 2);
    check(first.size() == 2, "fetch two");
    check(broker.pending("orders", "g", 0) == 2, "pending");
    check(broker.ack("orders", "g", 0, first[0].offset), "ack first");
    check(broker.committed("orders", "g", 0) == 1, "committed");
    const auto redelivered = broker.redeliver("orders", "g", 0);
    check(redelivered.size() == 1 && redelivered[0].offset == 1, "unacked redelivery");
    check(broker.ack("orders", "g", 0, 1), "ack second");
    check(broker.pending("orders", "g", 0) == 0, "no pending");
}

void test_redeliver_unacked() {
    Broker broker(1);
    for (int i = 0; i < 3; ++i) (void)broker.produce("orders", "k", payload(i), kEpoch);
    (void)broker.fetch("orders", "g", 0, 3);
    check(broker.ack("orders", "g", 0, 0), "ack first");
    const auto redelivered = broker.redeliver("orders", "g", 0);
    check(redelivered.size() == 2, "two unacked");
    check(redelivered[0].offset == 1, "starts at committed");
}

void test_multiple_groups() {
    Broker broker(1);
    for (int i = 0; i < 3; ++i) (void)broker.produce("orders", "k", payload(i), kEpoch);
    const auto a = broker.fetch("orders", "group-a", 0, 2);
    const auto b = broker.fetch("orders", "group-b", 0, 2);
    check(a.size() == 2 && b.size() == 2, "both groups read");
    (void)broker.ack("orders", "group-a", 0, 0);
    check(broker.committed("orders", "group-a", 0) == 1, "group a committed");
    check(broker.committed("orders", "group-b", 0) == 0, "group b independent");
}

void test_retention() {
    Broker broker(1, PartitionConfig{80, 32, 100});
    for (int i = 0; i < 20; ++i) {
        (void)broker.produce("orders", "k", payload(i, 40), kEpoch);
    }
    check(broker.earliest("orders", 0) > 0, "old segments deleted");
    check(broker.record_count("orders", 0) < 20, "records trimmed");
}

void test_offset_out_of_range() {
    Broker broker(1, PartitionConfig{80, 32, 100});
    for (int i = 0; i < 20; ++i) {
        (void)broker.produce("orders", "k", payload(i, 40), kEpoch);
    }
    expect_throw([&] { (void)broker.fetch("orders", "g", 0, 1); }, "out of range",
                 "retained-away offset rejected");
}

void test_truncate() {
    PartitionLog log(PartitionConfig{1000, 32, 0});
    for (int i = 0; i < 5; ++i) (void)log.append("k", payload(i), kEpoch);
    check(log.truncate(3), "truncate");
    check(log.next_offset() == 3, "next rewinds");
    check(log.read(3, 10).empty(), "truncated records gone");
    check(log.append("k", "new", kEpoch) == 3, "offset reused");
}

void test_rebuild() {
    Broker broker(1);
    for (int i = 0; i < 5; ++i) (void)broker.produce("orders", "k", payload(i), kEpoch);
    broker.rebuild("orders");
    check(broker.record_count("orders", 0) == 5, "records intact");
    check(broker.fetch("orders", "g", 0, 10).size() == 5, "fetch after rebuild");
}

void test_multi_topic() {
    Broker broker(2);
    (void)broker.produce("orders", "o1", "1", kEpoch);
    (void)broker.produce("payments", "p1", "2", kEpoch);
    check(broker.record_count("orders", 0) + broker.record_count("orders", 1) == 1,
          "orders independent");
    check(broker.record_count("payments", 0) + broker.record_count("payments", 1) == 1,
          "payments independent");
}

void test_end_to_end() {
    Broker broker(2);
    for (int i = 0; i < 20; ++i) {
        (void)broker.produce("orders", "key-" + std::to_string(i % 5), payload(i), kEpoch + i);
    }
    std::size_t consumed = 0;
    for (int partition = 0; partition < 2; ++partition) {
        const auto records = broker.fetch("orders", "g", partition, 100);
        consumed += records.size();
        if (!records.empty()) {
            (void)broker.ack("orders", "g", partition, records.back().offset);
        }
        check(broker.pending("orders", "g", partition) == 0, "partition fully acked");
    }
    check(consumed == 20, "all messages consumed");
    check(broker.committed("orders", "g", 0) + broker.committed("orders", "g", 1) == 20,
          "committed offsets");
}

}  // namespace archdesign::test
