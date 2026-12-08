// tests_store.cpp
//
// CommitLog、ConsumeQueue、IndexFile、dispatch、事务半消息、延迟消息。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {

Message message(const std::string& topic, int queue, std::string key, std::string tags,
                std::string body, i64 now) {
    Message m;
    m.topic = topic;
    m.queue_id = queue;
    m.key = std::move(key);
    m.tags = std::move(tags);
    m.body = std::move(body);
    m.store_time_ms = now;
    m.deliver_at_ms = now;
    m.size = message_size(m);
    return m;
}

}  // namespace

void test_commitlog_append() {
    Broker broker;
    check(broker.put("orders", 0, "k0", "A", "body0", kEpoch) == 0, "first commitlog offset");
    check(broker.put("orders", 0, "k1", "A", "body1", kEpoch) == 1, "second commitlog offset");
    check(broker.put("orders", 1, "k2", "B", "body2", kEpoch) == 2, "third commitlog offset");
    check(broker.commitlog_size() == 3, "commitlog length");
    check(broker.commitlog_bytes() > 0, "commitlog bytes");
}

void test_commitlog_read() {
    CommitLog log;
    (void)log.append(message("t", 0, "k0", "A", "b0", kEpoch));
    (void)log.append(message("t", 0, "k1", "A", "b1", kEpoch));
    const auto first = log.read(0);
    check(first.has_value() && first->body == "b0", "read first");
    check(!log.read(2).has_value(), "out of range");
    check(log.read_range(1, 5).size() == 1, "range read");
}

void test_consumequeue_append() {
    ConsumeQueue cq;
    Message m = message("orders", 1, "k", "TagA", "body", kEpoch);
    m.commitlog_offset = 42;
    const CQEntry entry = cq.append(m);
    check(entry.commitlog_offset == 42, "commitlog offset stored");
    check(entry.queue_offset == 0, "queue offset starts at 0");
    check(entry.tags_code == tags_code("TagA"), "tag hash stored");
    check(cq.size(QueueKey{"orders", 1}) == 1, "queue size");
}

void test_dispatch() {
    Broker broker;
    const Offset offset = broker.put("orders", 0, "k", "A", "body", kEpoch);
    check(broker.consumequeue_size("orders", 0) == 1, "dispatch adds CQ entry");
    const auto stored = broker.commitlog().read(offset);
    check(stored.has_value() && stored->queue_offset == 0, "queue offset assigned");
}

void test_pull() {
    Broker broker;
    (void)broker.put("orders", 0, "k0", "A", "b0", kEpoch);
    (void)broker.put("orders", 0, "k1", "A", "b1", kEpoch);
    (void)broker.put("orders", 0, "k2", "A", "b2", kEpoch);
    const auto first = broker.pull("orders", 0, 0, 2);
    check(first.size() == 2 && first[0].body == "b0" && first[1].body == "b1", "pull first two");
    const auto rest = broker.pull("orders", 0, 2, 10);
    check(rest.size() == 1 && rest[0].body == "b2", "pull remaining");
}

void test_tag_filter() {
    Broker broker;
    (void)broker.put("orders", 0, "k0", "A", "b0", kEpoch);
    (void)broker.put("orders", 0, "k1", "B", "b1", kEpoch);
    (void)broker.put("orders", 0, "k2", "A", "b2", kEpoch);
    const auto filtered = broker.pull("orders", 0, 0, 10, "A");
    check(filtered.size() == 2, "tag filter");
    check(filtered[0].body == "b0" && filtered[1].body == "b2", "filtered order");
}

void test_index_lookup() {
    Broker broker;
    (void)broker.put("orders", 0, "order-1001", "A", "created", kEpoch);
    (void)broker.put("orders", 0, "order-1002", "A", "created", kEpoch);
    (void)broker.put("orders", 0, "order-1001", "A", "paid", kEpoch);
    const auto found = broker.query("order-1001");
    check(found.size() == 2, "index returns both messages");
    check(found[0].body == "created" && found[1].body == "paid", "index order");
    check(broker.query("missing").empty(), "unknown key");
}

void test_multi_queue() {
    Broker broker;
    (void)broker.put("orders", 0, "k0", "A", "q0-a", kEpoch);
    (void)broker.put("orders", 1, "k1", "A", "q1-a", kEpoch);
    (void)broker.put("orders", 0, "k2", "A", "q0-b", kEpoch);
    check(broker.consumequeue_size("orders", 0) == 2, "queue 0 size");
    check(broker.consumequeue_size("orders", 1) == 1, "queue 1 size");
    check(broker.pull("orders", 0, 0, 10)[1].body == "q0-b", "queue 0 order");
    check(broker.pull("orders", 1, 0, 10)[0].body == "q1-a", "queue 1 independent");
}

void test_dispatch_idempotent() {
    Broker broker;
    (void)broker.put("orders", 0, "k", "A", "body", kEpoch);
    check(broker.dispatch_all() == 0, "already dispatched");
    check(broker.consumequeue_size("orders", 0) == 1, "no duplicate CQ entry");
}

void test_rebuild() {
    Broker broker;
    (void)broker.put("orders", 0, "k0", "A", "b0", kEpoch);
    (void)broker.put("orders", 0, "k1", "A", "b1", kEpoch);
    const Offset half = broker.put_prepared("orders", 0, "tx", "A", "committed", kEpoch);
    check(broker.commit(half, kEpoch + 1), "commit before rebuild");
    (void)broker.put_delayed("orders", 0, "delay", "A", "later", kEpoch, kEpoch + 1000);

    broker.rebuild_consume_queue();
    check(broker.consumequeue_size("orders", 0) == 3, "CQ rebuilt with committed transaction");
    check(broker.pull("orders", 0, 0, 10).size() == 3, "pull after rebuild");
    check(broker.query("k0").size() == 1, "index rebuilt");

    check(broker.consumequeue_size("orders", 0) == 3, "delayed message not visible after rebuild");
    check(broker.advance(kEpoch + 1000) == 1, "delayed message due after rebuild");
    check(broker.consumequeue_size("orders", 0) == 4, "delayed message visible");
}

void test_transaction_commit() {
    Broker broker;
    const Offset half = broker.put_prepared("orders", 0, "tx", "A", "half", kEpoch);
    check(broker.consumequeue_size("orders", 0) == 0, "half message not visible");
    check(broker.commit(half, kEpoch + 1), "commit half");
    check(broker.consumequeue_size("orders", 0) == 1, "committed message visible");
    check(broker.pull("orders", 0, 0, 10)[0].body == "half", "pull committed");
}

void test_transaction_rollback() {
    Broker broker;
    const Offset half = broker.put_prepared("orders", 0, "tx", "A", "half", kEpoch);
    check(broker.rollback(half), "rollback half");
    check(!broker.commit(half, kEpoch + 1), "rolled back cannot commit");
    check(broker.consumequeue_size("orders", 0) == 0, "rolled back not visible");
    check(broker.query("tx").empty(), "rolled back not indexed");
}

void test_delay() {
    Broker broker;
    (void)broker.put_delayed("orders", 0, "delay", "A", "later", kEpoch, kEpoch + 100);
    check(broker.consumequeue_size("orders", 0) == 0, "delayed not visible yet");
    check(broker.advance(kEpoch + 50) == 0, "not due");
    check(broker.advance(kEpoch + 100) == 1, "due");
    check(broker.consumequeue_size("orders", 0) == 1, "delayed visible");
    check(broker.pull("orders", 0, 0, 10)[0].body == "later", "pull delayed");
}

void test_prepared_order() {
    Broker broker;
    const Offset p0 = broker.put_prepared("orders", 0, "p0", "A", "prepared", kEpoch);
    (void)broker.put("orders", 0, "p1", "A", "normal", kEpoch);
    check(broker.consumequeue_size("orders", 0) == 1, "normal only at first");
    check(broker.commit(p0, kEpoch + 1), "commit prepared");
    const auto messages = broker.pull("orders", 0, 0, 10);
    check(messages.size() == 2, "both visible");
    check(messages[0].body == "normal" && messages[1].body == "prepared",
          "CQ order follows commit order");
}

}  // namespace archdesign::test
