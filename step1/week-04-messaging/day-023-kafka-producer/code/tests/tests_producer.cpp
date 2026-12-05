// tests_producer.cpp
//
// 攒批、linger、flush、acks、重试、幂等去重、乱序、背压、分区。

#include <stdexcept>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {

ProducerConfig config() {
    ProducerConfig cfg;
    cfg.batch_size = 100;
    cfg.linger_ms = 10;
    cfg.buffer_memory = 4096;
    cfg.retries = 1;
    return cfg;
}

}  // namespace

void test_batch_accumulate() {
    Broker broker;
    ProducerConfig cfg = config();
    cfg.batch_size = 200;
    Producer producer(broker, cfg);
    const std::string payload(20, 'x');
    for (int i = 0; i < 4; ++i) {
        producer.send(0, "k" + std::to_string(i), payload, kEpoch);
    }
    check(producer.pending_batches() == 1, "small records share one batch");
    const auto results = producer.flush(kEpoch);
    check(results.size() == 1, "one batch sent");
    check(broker.record_count(0) == 4, "four records appended");

    ProducerConfig idem = config();
    idem.batch_size = 200;
    idem.idempotent = true;
    Producer multi(broker, idem);
    for (int i = 0; i < 4; ++i) multi.send(0, "m" + std::to_string(i), payload, kEpoch + 1);
    (void)multi.flush(kEpoch + 1);
    for (int i = 0; i < 4; ++i) multi.send(0, "n" + std::to_string(i), payload, kEpoch + 2);
    check(multi.pending_batches() == 1, "second batch accumulated");
    const auto second = multi.flush(kEpoch + 2);
    check(second.size() == 1 && second[0].error.empty(),
          "second idempotent batch accepted: " +
              (second.empty() ? std::string("empty") : second[0].error));
    check(broker.record_count(0) == 12, "sequence advances by record count");
}

void test_linger() {
    Broker broker;
    ProducerConfig cfg = config();
    cfg.batch_size = 1000;
    cfg.linger_ms = 50;
    Producer producer(broker, cfg);
    producer.send(0, "k", "v", kEpoch);

    check(producer.poll(kEpoch).empty(), "not ready before linger");
    check(producer.poll(kEpoch + 50).size() == 1, "ready after linger");
    check(broker.record_count(0) == 1, "record appended");
}

void test_flush() {
    Broker broker;
    Producer producer(broker, config());
    producer.send(0, "k", "v", kEpoch);
    const auto results = producer.flush(kEpoch);
    check(results.size() == 1, "flush forces an immature batch");
    check(results[0].acked, "leader ack");
}

void test_partitions() {
    Broker broker;
    Producer producer(broker, config());
    producer.send(0, "a", "1", kEpoch);
    producer.send(1, "b", "2", kEpoch);
    check(producer.pending_batches() == 2, "one batch per partition");
    const auto results = producer.flush(kEpoch);
    check(results.size() == 2, "two batches sent");
    check(broker.record_count(0) == 1 && broker.record_count(1) == 1, "both partitions");
}

void test_acks() {
    {
        Broker broker;
        ProducerConfig cfg = config();
        cfg.acks = AckMode::None;
        Producer producer(broker, cfg);
        producer.send(0, "k", "v", kEpoch);
        const auto result = producer.flush(kEpoch);
        check(!result[0].acked, "acks=0 has no ack");
        check(broker.record_count(0) == 1, "broker still appends");
    }
    {
        Broker broker;
        ProducerConfig cfg = config();
        cfg.acks = AckMode::All;
        Producer producer(broker, cfg);
        producer.send(0, "k", "v", kEpoch);
        check(producer.flush(kEpoch)[0].acked, "acks=all with enough ISR");
    }
    {
        Broker broker;
        broker.set_isr(0);
        broker.set_min_isr(1);
        ProducerConfig cfg = config();
        cfg.acks = AckMode::All;
        cfg.retries = 0;
        Producer producer(broker, cfg);
        producer.send(0, "k", "v", kEpoch);
        const auto result = producer.flush(kEpoch);
        check(!result[0].error.empty(), "acks=all fails with insufficient ISR");
        check(broker.record_count(0) == 0, "not appended");
    }
}

void test_retry_success() {
    Broker broker;
    broker.fail_next(1);
    Producer producer(broker, config());
    producer.send(0, "k", "v", kEpoch);
    const auto results = producer.flush(kEpoch);
    check(results[0].acked, "retry succeeded");
    check(results[0].attempts == 2, "initial + one retry");
    check(broker.record_count(0) == 1, "only one record after retry");
}

void test_retry_exhausted() {
    Broker broker;
    broker.fail_next(10);
    Producer producer(broker, config());
    producer.send(0, "k", "v", kEpoch);
    const auto results = producer.flush(kEpoch);
    check(!results[0].error.empty(), "retry exhausted");
    check(results[0].attempts == 2, "initial + one retry");
    check(broker.record_count(0) == 0, "no record");
}

void test_idempotent_duplicate() {
    Broker broker;
    ProducerConfig cfg = config();
    cfg.idempotent = true;
    Producer producer(broker, cfg);
    broker.fail_after_next_append(true);
    producer.send(0, "k", "v", kEpoch);
    const auto results = producer.flush(kEpoch);
    check(results[0].acked, "retry after append is acked as duplicate");
    check(results[0].duplicate, "broker reports duplicate");
    check(results[0].attempts == 2, "two attempts");
    check(broker.record_count(0) == 1, "idempotence prevents duplicate append");
}

void test_non_idempotent_duplicate() {
    Broker broker;
    Producer producer(broker, config());
    broker.fail_after_next_append(true);
    producer.send(0, "k", "v", kEpoch);
    const auto results = producer.flush(kEpoch);
    check(!results[0].duplicate, "no dedup without idempotence");
    check(broker.record_count(0) == 2, "retry appends a duplicate");
}

void test_out_of_order() {
    Broker broker;
    ProducerBatch first(0, 100, kEpoch, true);
    (void)first.try_append(Record{"a", "1", kEpoch});
    first.set_producer_id(0);
    first.set_sequence(0);
    (void)broker.produce(first, AckMode::Leader);

    ProducerBatch gap(0, 100, kEpoch, true);
    (void)gap.try_append(Record{"b", "2", kEpoch});
    gap.set_producer_id(0);
    gap.set_sequence(2);
    expect_throw([&] { (void)broker.produce(gap, AckMode::Leader); }, "out of order",
                 "sequence gap rejected");
}

void test_buffer_full() {
    Broker broker;
    ProducerConfig cfg = config();
    cfg.buffer_memory = 70;
    Producer producer(broker, cfg);
    producer.send(0, "a", std::string(30, 'x'), kEpoch);
    expect_throw([&] { producer.send(0, "b", std::string(30, 'x'), kEpoch); }, "buffer",
                 "producer buffer is bounded");
}

void test_batch_full_ready() {
    RecordAccumulator accumulator(AccumulatorConfig{70, 1000, 4096, false});
    (void)accumulator.append(0, Record{"k", std::string(50, 'x'), kEpoch}, kEpoch);
    check(accumulator.ready(kEpoch).size() == 1, "full batch is ready immediately");
}

void test_order_preserved() {
    Broker broker;
    ProducerConfig cfg = config();
    cfg.batch_size = 1;
    cfg.idempotent = true;
    cfg.retries = 2;
    Producer producer(broker, cfg);
    broker.fail_next(1);
    producer.send(0, "a", "1", kEpoch);
    producer.send(0, "b", "2", kEpoch);
    const auto results = producer.flush(kEpoch);
    check(results.size() == 2, "two batches");
    const auto records = broker.records(0);
    check(records.size() == 2, "two records");
    check(records[0].key == "a" && records[1].key == "b", "retry does not reorder");
}

void test_partition_for() {
    const Partition a = partition_for("order-1001", 8);
    const Partition b = partition_for("order-1001", 8);
    check(a == b, "same key maps to same partition");
    check(a >= 0 && a < 8, "partition in range");
    expect_throw([&] { (void)partition_for("k", 0); }, "positive",
                 "zero partitions rejected");
}

}  // namespace archdesign::test
