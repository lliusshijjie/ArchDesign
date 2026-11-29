// tests_group.cpp
//
// Consumer group 的 last_delivered、PEL、ACK、pending 视图、noack。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_group_read() {
    Broker broker;
    for (int i = 0; i < 3; ++i) broker.xadd(fields({{"i", std::to_string(i)}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});

    const auto first = broker.xreadgroup("g", "c1", 2, kEpoch, false);
    check(first.size() == 2, "read two new entries");
    check(broker.group("g").last_delivered_id() == first[1].id, "last delivered updates");
    check(broker.xpending("g").count == 2, "two pending");

    const auto second = broker.xreadgroup("g", "c1", 2, kEpoch, false);
    check(second.size() == 1, "only one new entry remains");
    check(broker.group("g").lag(broker.stream()) == 0, "group caught up");
    check(broker.xpending("g").count == 3, "all three are pending");
}

void test_group_start_last() {
    Broker broker;
    broker.xadd(fields({{"old", "1"}}), std::nullopt, 0, kEpoch);
    broker.xadd(fields({{"old", "2"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", broker.stream().last_id());

    broker.xadd(fields({{"new", "3"}}), std::nullopt, 0, kEpoch + 1);
    broker.xadd(fields({{"new", "4"}}), std::nullopt, 0, kEpoch + 1);
    const auto entries = broker.xreadgroup("g", "c1", 10, kEpoch + 1, false);
    check(entries.size() == 2, "group created at $ only sees new entries");
    check(entries[0].fields[0].name == "new", "first new entry");
}

void test_ack() {
    Broker broker;
    const Id a = broker.xadd(fields({{"k", "a"}}), std::nullopt, 0, kEpoch);
    const Id b = broker.xadd(fields({{"k", "b"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 10, kEpoch, false);
    check(broker.xpending("g").count == 2, "two pending");

    check(broker.xack("g", {a}) == 1, "ack first");
    check(broker.xpending("g").count == 1, "one pending left");
    check(broker.xack("g", {a}) == 0, "double ack returns zero");
    check(broker.xack("g", {b}) == 1, "ack second");
    check(broker.xpending("g").count == 0, "PEL empty");
}

void test_pending_summary() {
    Broker broker;
    for (int i = 0; i < 3; ++i) broker.xadd(fields({{"i", std::to_string(i)}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 2, kEpoch, false);
    (void)broker.xreadgroup("g", "c2", 1, kEpoch, false);

    const PendingSummary summary = broker.xpending("g");
    check(summary.count == 3, "three pending");
    check(summary.consumers.at("c1") == 2, "c1 has two");
    check(summary.consumers.at("c2") == 1, "c2 has one");
    check(summary.min_id.has_value() && summary.max_id.has_value(), "min/max IDs present");
    check(*summary.min_id < *summary.max_id, "min < max");
}

void test_read_pending() {
    Broker broker;
    broker.xadd(fields({{"k", "v"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 1, kEpoch, false);

    const auto pending = broker.xreadgroup_pending("g", "c1", 10, kEpoch + 100);
    check(pending.size() == 1, "consumer can read its own PEL");
    const auto range = broker.xpending_range("g", Id{0, 0}, Id{UINT64_MAX, UINT64_MAX}, 10, "c1", 0,
                                             kEpoch + 100);
    check(range.size() == 1, "XPENDING range sees it");
    check(range[0].delivery_count == 2, "history read increments delivery count");
}

void test_autoclaim() {
    Broker broker;
    for (int i = 0; i < 3; ++i) broker.xadd(fields({{"i", std::to_string(i)}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 3, kEpoch, false);

    const ClaimResult first = broker.xautoclaim("g", "c2", 500, Id{0, 0}, 2, kEpoch + 1000, false);
    check(first.claimed.size() == 2, "claim two idle entries");
    check(first.next != Id{0, 0}, "cursor points to remaining entry");
    check(first.claimed[0].second.consumer == "c2", "new owner");
    check(first.claimed[0].second.delivery_count == 2, "delivery count increments");
    check(broker.xpending("g").consumers.at("c2") == 2, "c2 owns two pending");

    const ClaimResult second = broker.xautoclaim("g", "c2", 500, first.next, 10, kEpoch + 1000, false);
    check(second.claimed.size() == 1, "cursor claims the rest");
    check(second.next == (Id{0, 0}), "end cursor is 0-0");
}

void test_autoclaim_deleted() {
    Broker broker;
    const Id a = broker.xadd(fields({{"k", "a"}}), std::nullopt, 0, kEpoch);
    (void)broker.xadd(fields({{"k", "b"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 2, kEpoch, false);

    check(broker.xdel(a), "delete stream entry");
    check(broker.xpending("g").count == 2, "XDEL does not remove PEL entry");
    const ClaimResult result = broker.xautoclaim("g", "c2", 0, Id{0, 0}, 10, kEpoch + 1, false);
    check(result.deleted.size() == 1, "XAUTOCLAIM reports the deleted entry");
    check(result.deleted[0] == a, "deleted ID matches");
    check(broker.xpending("g").count == 1, "zombie removed from PEL");
}

void test_xclaim() {
    Broker broker;
    const Id a = broker.xadd(fields({{"k", "a"}}), std::nullopt, 0, kEpoch);
    (void)broker.xadd(fields({{"k", "b"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 1, kEpoch, false);

    const auto claimed = broker.xclaim("g", "c2", 500, {a}, kEpoch + 1000, false, false);
    check(claimed.size() == 1, "XCLAIM moves ownership");
    check(claimed[0].second.delivery_count == 2, "XCLAIM increments delivery count");
    check(broker.xpending("g").consumers.at("c2") == 1, "c2 now owns the pending entry");

    const Id b = broker.stream().last_id();
    const auto forced = broker.xclaim("g", "c3", 0, {b}, kEpoch + 1000, true, true);
    check(forced.size() == 1, "XCLAIM FORCE creates a PEL entry for an existing ID");
    check(forced[0].second.consumer == "c3", "forced owner");
}

void test_noack() {
    Broker broker;
    broker.xadd(fields({{"k", "v"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    const auto entries = broker.xreadgroup("g", "c1", 1, kEpoch, true);
    check(entries.size() == 1, "NOACK still reads");
    check(broker.xpending("g").count == 0, "NOACK does not create PEL");
}

void test_groups_info() {
    Broker broker;
    broker.xadd(fields({{"k", "a"}}), std::nullopt, 0, kEpoch);
    broker.xadd(fields({{"k", "b"}}), std::nullopt, 0, kEpoch);
    broker.create_group("g", Id{0, 0});
    (void)broker.xreadgroup("g", "c1", 1, kEpoch, false);

    const auto groups = broker.xinfo_groups();
    check(groups.size() == 1, "one group");
    check(groups[0].pending == 1, "one pending");
    check(groups[0].consumers == 1, "one consumer");
    check(groups[0].lag == 1, "one entry lag");

    broker.group("g").create_consumer("idle", kEpoch);
    check(broker.group("g").consumers().size() == 2, "consumer created");
    check(broker.group("g").delete_consumer("idle"), "consumer deleted");
    check(broker.group("g").consumers().size() == 1, "only c1 remains");
    check(broker.destroy_group("g"), "group destroyed");
    check(broker.group_names().empty(), "no groups");
}

}  // namespace archdesign::test
