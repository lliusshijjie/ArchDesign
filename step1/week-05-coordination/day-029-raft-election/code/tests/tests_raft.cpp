// tests_raft.cpp
//
// 选举、term、日志复制、commit、冲突/分区/追赶。

#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_initial_follower() {
    RaftCluster cluster(3);
    for (int i = 0; i < 3; ++i) {
        check(cluster.node(i).role() == Role::Follower, "initial follower");
        check(cluster.node(i).term() == 0, "initial term");
    }
}

void test_single_node_leader() {
    RaftCluster cluster(1);
    check(cluster.run_until_leader(20), "single node elects");
    check(cluster.node(0).role() == Role::Leader, "single node becomes leader");
    check(cluster.leader() == 0, "leader id");
}

void test_majority_election() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "election succeeds");
    check(cluster.leader_count() == 1, "one leader");
    check(cluster.node(cluster.leader()).term() == 1, "term 1");
    for (int i = 0; i < 3; ++i) {
        check(cluster.node(i).term() == 1, "all nodes see term");
    }
}

void test_vote_rejects_stale() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const Term current = cluster.node(0).term();
    const VoteResponse response =
        cluster.node(0).handle_request_vote(RequestVote{current - 1, 1, 0, 0});
    check(!response.granted, "stale term vote rejected");
    check(response.term == current, "response carries current term");
}

void test_log_up_to_date() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId leader = cluster.leader();
    (void)cluster.propose("a");
    cluster.tick();

    const Term term = cluster.node(leader).term();
    const VoteResponse response = cluster.node(leader).handle_request_vote(
        RequestVote{term + 1, (leader + 1) % 3, 0, 0});
    check(!response.granted, "candidate with stale log rejected");
}

void test_heartbeat() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId leader = cluster.leader();
    cluster.tick();
    for (int i = 0; i < 3; ++i) {
        if (i == leader) continue;
        check(cluster.node(i).leader_id() == leader, "follower knows leader");
        check(cluster.node(i).election_elapsed() == 0, "heartbeat resets timer");
    }
}

void test_replicate() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    (void)cluster.propose("a");
    (void)cluster.propose("b");
    cluster.tick();
    cluster.tick();
    for (int i = 0; i < 3; ++i) {
        check(cluster.node(i).last_log_index() == 2, "all logs replicated");
        check(cluster.node(i).log()[1].command == "a", "entry a");
        check(cluster.node(i).log()[2].command == "b", "entry b");
    }
}

void test_commit() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    (void)cluster.propose("a");
    cluster.tick();
    check(cluster.node(cluster.leader()).commit_index() == 1, "leader commits");
    cluster.tick();
    for (int i = 0; i < 3; ++i) {
        check(cluster.node(i).commit_index() == 1, "follower learns commit");
    }
}

void test_log_conflict() {
    RaftNode node(0, 3, 10);
    const AppendEntries old{2, 1, 0, 0, {LogEntry{1, 2, "old"}}, 0};
    (void)node.handle_append_entries(old);
    check(node.log()[1].command == "old", "old entry accepted");

    const AppendEntries replacement{3, 2, 0, 0, {LogEntry{1, 3, "new"}}, 0};
    (void)node.handle_append_entries(replacement);
    check(node.log().size() == 2, "conflicting suffix truncated");
    check(node.log()[1].term == 3, "new term wins");
    check(node.log()[1].command == "new", "new command");
}

void test_term_fencing() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId leader = cluster.leader();
    const NodeId follower = (leader + 1) % 3;
    const Term term = cluster.node(follower).term();

    const AppendEntries stale{term - 1, leader, 0, 0, {}, 0};
    const AppendEntriesResponse response = cluster.node(follower).handle_append_entries(stale);
    check(!response.success, "stale leader rejected");
    check(cluster.node(follower).term() == term, "term unchanged");
}

void test_partition_minority() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId leader = cluster.leader();
    cluster.isolate(leader);
    (void)cluster.node(leader).propose("minority");
    cluster.tick();
    check(cluster.node(leader).commit_index() == 0, "minority cannot commit");
}

void test_partition_majority() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId old_leader = cluster.leader();
    const Term old_term = cluster.node(old_leader).term();
    cluster.isolate(old_leader);

    NodeId new_leader = -1;
    for (int i = 0; i < 20 && new_leader < 0; ++i) {
        cluster.tick();
        for (NodeId id = 0; id < 3; ++id) {
            if (id != old_leader && cluster.node(id).role() == Role::Leader) {
                new_leader = id;
                break;
            }
        }
    }
    check(new_leader >= 0, "majority elects new leader");
    check(cluster.node(new_leader).term() > old_term, "new term");

    (void)cluster.node(new_leader).propose("majority");
    cluster.tick();
    check(cluster.node(new_leader).commit_index() == 1, "majority commits");
    check(cluster.node(old_leader).commit_index() == 0, "old leader cannot commit");
}

void test_catch_up() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId leader = cluster.leader();
    const NodeId lagging = (leader + 1) % 3;
    cluster.isolate(lagging);
    (void)cluster.propose("a");
    cluster.tick();
    cluster.tick();
    check(cluster.node(lagging).last_log_index() == 0, "lagging node missed entry");

    cluster.reconnect_all();
    cluster.tick();
    cluster.tick();
    check(cluster.node(lagging).last_log_index() == 1, "lagging node catches up");
    check(cluster.node(lagging).commit_index() == 1, "lagging commit catches up");
}

void test_end_to_end() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    (void)cluster.propose("a");
    (void)cluster.propose("b");
    (void)cluster.propose("c");
    for (int i = 0; i < 4; ++i) cluster.tick();
    const NodeId leader = cluster.leader();
    check(cluster.node(leader).commit_index() == 3, "committed three");
    for (int i = 0; i < 3; ++i) {
        check(cluster.node(i).last_log_index() == 3, "all logs");
        check(cluster.node(i).log()[3].command == "c", "last command");
    }
}

}  // namespace archdesign::test
