// tests_group.cpp
//
// 分配策略、Join/Sync、generation、rebalance、offset commit/fetch、session timeout。

#include <map>
#include <set>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

namespace {

Assignment simple_assignment() {
    return Assignment{{"c1", {0, 1}}, {"c2", {2, 3}}};
}

}  // namespace

void test_range_assignment() {
    const auto assignment = assign_range({"c1", "c2", "c3"}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    check(assignment.at("c1").size() == 4, "range first gets extra");
    check(assignment.at("c2").size() == 3, "range second");
    check(assignment.at("c3").size() == 3, "range third");
    check(validate_assignment(assignment, {"c1", "c2", "c3"}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}),
          "range covers all partitions");
}

void test_round_robin() {
    const auto assignment = assign_round_robin({"c1", "c2", "c3"}, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9});
    check(assignment.at("c1") == (PartitionList{0, 3, 6, 9}), "round robin c1");
    check(assignment.at("c2") == (PartitionList{1, 4, 7}), "round robin c2");
    check(assignment.at("c3") == (PartitionList{2, 5, 8}), "round robin c3");
}

void test_cooperative() {
    const Assignment previous{{"c1", {0, 1, 2}}, {"c2", {3, 4, 5}}};
    const auto plan = assign_cooperative(previous, {"c1", "c2"}, {0, 1, 2, 3, 4, 5, 6, 7});
    check(plan.revoked.empty(), "no partition revoked when only adding");
    check(plan.assignment.at("c1").size() == 4, "c1 keeps old and gets one new");
    check(plan.assignment.at("c2").size() == 4, "c2 keeps old and gets one new");
    check(validate_assignment(plan.assignment, {"c1", "c2"}, {0, 1, 2, 3, 4, 5, 6, 7}),
          "cooperative assignment valid");
}

void test_cooperative_revoked() {
    const Assignment previous{{"c1", {0, 1, 2}}, {"c2", {3, 4, 5}}};
    const auto plan = assign_cooperative(previous, {"c1"}, {0, 1, 2, 3, 4, 5});
    check(plan.revoked.count("c2") == 1, "removed member's partitions revoked");
    check(plan.revoked.at("c2") == (PartitionList{3, 4, 5}), "revoked list");
    check(plan.assignment.at("c1").size() == 6, "survivor takes all");
}

void test_join() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    const auto first = group.join("c1", {"orders"}, kEpoch);
    check(first.generation == 1, "first generation");
    check(first.leader == "c1", "first member is leader");
    check(group.state() == GroupState::PreparingRebalance, "join triggers rebalance");

    const auto second = group.join("c2", {"orders"}, kEpoch);
    check(second.generation == 2, "second join increments generation");
    check(second.leader == "c1", "leader stays c1");
    check(second.members.size() == 2, "two members");
}

void test_sync() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    (void)group.join("c1", {"orders"}, kEpoch);
    (void)group.join("c2", {"orders"}, kEpoch);
    const Generation generation = group.generation();

    const auto leader = group.sync("c1", generation, simple_assignment(), kEpoch);
    check(leader.assignment == (PartitionList{0, 1}), "leader assignment");
    check(group.state() == GroupState::Stable, "sync makes group stable");

    const auto follower = group.sync("c2", generation, std::nullopt, kEpoch);
    check(follower.assignment == (PartitionList{2, 3}), "follower gets assignment");
}

void test_rebalance_add() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    (void)group.join("c1", {"orders"}, kEpoch);
    const auto first = group.sync("c1", group.generation(), Assignment{{"c1", {0, 1, 2}}}, kEpoch);
    check(first.assignment.size() == 3, "initial assignment");

    (void)group.join("c2", {"orders"}, kEpoch);
    check(group.state() == GroupState::PreparingRebalance, "new member triggers rebalance");
    check(group.assignments().empty(), "old assignment cleared");
    check(group.generation() == 2, "generation bumped");

    const auto second = group.sync("c1", group.generation(),
                                   Assignment{{"c1", {0, 1}}, {"c2", {2}}}, kEpoch);
    check(second.assignment == (PartitionList{0, 1}), "new assignment c1");
    check(group.sync("c2", group.generation(), std::nullopt, kEpoch).assignment ==
              (PartitionList{2}),
          "new assignment c2");
}

void test_leave() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    (void)group.join("c1", {"orders"}, kEpoch);
    (void)group.join("c2", {"orders"}, kEpoch);
    (void)group.sync("c1", group.generation(), simple_assignment(), kEpoch);

    check(group.leave("c1", kEpoch), "leave returns true");
    check(group.members() == (std::vector<std::string>{"c2"}), "c2 remains");
    check(group.leader() == "c2", "leader re-elected");
    check(group.generation() == 3, "leave increments generation");
    check(group.state() == GroupState::PreparingRebalance, "remaining member must rejoin");
    check(!group.leave("missing", kEpoch), "unknown leave returns false");
}

void test_commit_fetch() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    (void)group.join("c1", {"orders"}, kEpoch);
    (void)group.sync("c1", group.generation(), Assignment{{"c1", {0}}}, kEpoch);
    group.commit("c1", group.generation(), {{0, 42}}, kEpoch);

    check(group.fetch(0).has_value() && *group.fetch(0) == 42, "committed offset fetched");
    check(offsets.committed_generation("orders", 0) == group.generation(), "generation stored");
}

void test_generation_fence() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    (void)group.join("c1", {"orders"}, kEpoch);
    (void)group.sync("c1", group.generation(), Assignment{{"c1", {0}}}, kEpoch);
    const Generation old_generation = group.generation();

    (void)group.join("c2", {"orders"}, kEpoch);
    expect_throw([&] { group.commit("c1", old_generation, {{0, 10}}, kEpoch); },
                 "illegal generation", "old generation commit rejected");
}

void test_unknown_member() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets);
    (void)group.join("c1", {"orders"}, kEpoch);
    expect_throw([&] { (void)group.sync("ghost", group.generation(), std::nullopt, kEpoch); },
                 "unknown member", "unknown sync");
    expect_throw([&] { group.commit("ghost", group.generation(), {{0, 1}}, kEpoch); },
                 "unknown member", "unknown commit");
}

void test_reset_policy() {
    OffsetStore offsets;
    offsets.set_log_end(0, 100);
    check(!offsets.fetch_or_reset("g", 0, ResetPolicy::None).has_value(), "no committed offset");
    check(offsets.fetch_or_reset("g", 0, ResetPolicy::Earliest) == 0, "earliest resets to 0");
    check(offsets.fetch_or_reset("g", 0, ResetPolicy::Latest) == 100, "latest resets to log end");

    offsets.commit("g", "c1", 1, {{0, 42}});
    check(offsets.fetch_or_reset("g", 0, ResetPolicy::Earliest) == 42, "committed wins over reset");
}

void test_heartbeat_expire() {
    OffsetStore offsets;
    GroupCoordinator group("orders", offsets, 10'000);
    (void)group.join("c1", {"orders"}, kEpoch);
    (void)group.join("c2", {"orders"}, kEpoch);
    check(group.heartbeat("c1", kEpoch + 5'000), "heartbeat c1");
    check(group.heartbeat("c2", kEpoch + 15'000), "heartbeat c2");

    check(group.expire(kEpoch + 16'000) == 1, "c1 expires");
    check(group.members() == (std::vector<std::string>{"c2"}), "c2 remains");
    check(group.generation() == 3, "expiry increments generation");
}

void test_validate() {
    const MemberList members{"c1", "c2"};
    const PartitionList partitions{0, 1, 2};
    check(!validate_assignment(Assignment{{"c1", {0, 1}}}, members, partitions),
          "missing partition rejected");
    check(!validate_assignment(Assignment{{"c1", {0, 1}}, {"c2", {1, 2}}}, members, partitions),
          "duplicate partition rejected");
    check(!validate_assignment(Assignment{{"c1", {0, 1, 2}}, {"ghost", {}}}, members, partitions),
          "unknown member rejected");
    check(validate_assignment(Assignment{{"c1", {0, 1}}, {"c2", {2}}}, members, partitions),
          "valid assignment accepted");
}

}  // namespace archdesign::test
