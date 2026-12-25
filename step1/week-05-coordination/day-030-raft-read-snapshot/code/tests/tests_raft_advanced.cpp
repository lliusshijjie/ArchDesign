// tests_raft_advanced.cpp
//
// 验证 ReadIndex、LeaseRead、Snapshot/InstallSnapshot、Learner 与 Joint Consensus。

#include <set>
#include <string>

#include "test_support.hpp"

namespace archdesign::test {

void test_noop_on_election() {
    ClusterConfig cfg;
    cfg.voters = {0, 1, 2};
    RaftNode solo(0, cfg, 10);
    check(solo.start_election(), "start election");
    solo.handle_vote_response(1, VoteResponse{solo.term(), true});
    check(solo.role() == Role::Leader, "won majority");
    check(solo.last_log_index() == 1, "noop appended on election");
    check(solo.entry_at(1).type == EntryType::Noop, "entry 1 is noop");
    check(!solo.has_committed_current_term(), "noop not committed before peer ack");

    solo.handle_append_response(1, AppendEntriesResponse{solo.term(), true, 1, 0});
    check(solo.has_committed_current_term(), "noop committed after majority ack");
}

void test_kv_apply() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    (void)cluster.propose("SET a 1");
    (void)cluster.propose("SET b hello world");
    (void)cluster.propose("DEL a");
    cluster.tick();
    cluster.tick();

    for (int i = 0; i < 3; ++i) {
        check(!cluster.node(i).get_kv("a").has_value(), "key a deleted");
        check(cluster.node(i).get_kv("b") == "hello world", "key b matches");
    }
}

void test_read_index_linearizable() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    (void)cluster.propose("SET x 42");
    cluster.tick();
    cluster.reset_counters();

    const ReadResult res = cluster.read_index(lid, "x");
    check(res.status == ReadStatus::Ok, "read_index ok");
    check(res.value == "42", "read_index returns latest value");
    check(res.read_index == 2, "read_index matches commit index");
    check(cluster.read_rpc_count() == 2, "read_index confirms quorum via heartbeat RPCs");
}

void test_read_index_rejects_partitioned() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId old_leader = cluster.leader();
    (void)cluster.propose("SET k v1");
    cluster.tick();

    cluster.isolate(old_leader);
    const ReadResult res = cluster.read_index(old_leader, "k");
    check(res.status == ReadStatus::QuorumLost, "isolated leader cannot serve ReadIndex");
}

void test_lease_read_fast_path() {
    RaftCluster cluster(3, 10, 5);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    (void)cluster.propose("SET hot val");
    cluster.tick();
    cluster.reset_counters();

    const ReadResult res = cluster.lease_read(lid, "hot");
    check(res.status == ReadStatus::Ok, "lease read ok");
    check(res.value == "val", "lease read value");
    check(cluster.read_rpc_count() == 0, "lease read performs zero RPCs");
}

void test_lease_read_expires() {
    RaftCluster cluster(3, 10, 3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    (void)cluster.propose("SET k v");
    cluster.tick();

    cluster.isolate(lid);
    for (int i = 0; i < 4; ++i) cluster.tick();
    const ReadResult res = cluster.lease_read(lid, "k");
    check(res.status == ReadStatus::LeaseExpired, "lease expires without quorum heartbeats");
}

void test_snapshot_compact() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    for (int i = 0; i < 20; ++i) {
        (void)cluster.propose("SET k" + std::to_string(i) + " v" + std::to_string(i));
    }
    cluster.tick();
    cluster.tick();

    const LogIndex applied = cluster.node(lid).last_applied();
    check(applied == 21, "noop + 20 commands applied");
    check(cluster.node(lid).take_snapshot(), "snapshot succeeds");
    check(cluster.node(lid).snapshot_index() == 21, "snapshot index advanced");
    check(cluster.node(lid).log_entry_count() == 0, "log compacted");
    check(cluster.node(lid).get_kv("k19") == "v19", "state machine intact after snapshot");
}

void test_install_snapshot_lagging() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    const NodeId lagging = (lid + 1) % 3;
    cluster.tick();

    cluster.isolate(lagging);
    for (int i = 0; i < 15; ++i) {
        (void)cluster.propose("SET item" + std::to_string(i) + " " + std::to_string(i * 10));
    }
    cluster.tick();
    cluster.tick();
    check(cluster.node(lid).take_snapshot(), "leader compacts log");

    cluster.reconnect_all();
    cluster.reset_counters();
    cluster.tick();
    check(cluster.snapshot_rpc_count() == 1, "InstallSnapshot sent to lagging peer");
    check(cluster.node(lagging).snapshot_index() == cluster.node(lid).snapshot_index(),
          "lagging peer installed snapshot");
    check(cluster.node(lagging).get_kv("item14") == "140", "lagging state restored");

    (void)cluster.propose("SET after_snap ok");
    cluster.tick();
    cluster.tick();
    check(cluster.node(lagging).get_kv("after_snap") == "ok", "tail replication resumes");
}

void test_install_snapshot_stale_ignored() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    (void)cluster.propose("SET a 1");
    (void)cluster.propose("SET b 2");
    cluster.tick();
    cluster.tick();
    check(cluster.node(lid).take_snapshot(), "snapshot at index 3");

    Snapshot stale;
    stale.last_included_index = 2;
    stale.last_included_term = 1;
    stale.kv["a"] = "corrupt";
    stale.config = cluster.node(lid).config();

    const InstallSnapshotResponse resp =
        cluster.node(lid).handle_install_snapshot(InstallSnapshot{cluster.node(lid).term(), 1, stale});
    check(!resp.applied, "stale snapshot ignored");
    check(cluster.node(lid).get_kv("a") == "1", "state untouched");
}

void test_learner_replication() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    ClusterConfig cfg = cluster.node(lid).config();
    cfg.learners.insert(3);
    cluster.add_node(3, cfg, 25);

    check(cluster.node(lid).propose_add_learner(3), "add learner");
    (void)cluster.propose("SET role learner_ok");
    cluster.tick();
    cluster.tick();

    check(cluster.node(3).get_kv("role") == "learner_ok", "learner receives entries");
    check(!cluster.node(3).tick(), "learner does not start elections");
    const VoteResponse vr = cluster.node(3).handle_request_vote(
        RequestVote{cluster.node(3).term() + 5, 1, 99, 99});
    check(!vr.granted, "learner does not grant votes");
}

void test_joint_consensus_quorum() {
    ClusterConfig joint;
    joint.voters = {0, 1, 2};
    joint.new_voters = {0, 1, 2, 3, 4};

    check(!joint.has_quorum({0, 1}), "majority of old only is insufficient in joint");
    check(!joint.has_quorum({2, 3, 4}), "majority of new only is insufficient in joint");
    check(joint.has_quorum({0, 1, 3}), "majorities of both old and new satisfy joint");
}

void test_membership_expand_3_to_5() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();
    ClusterConfig base = cluster.node(lid).config();
    base.learners = {3, 4};
    cluster.add_node(3, base, 30);
    cluster.add_node(4, base, 31);

    check(cluster.node(lid).propose_add_learner(3), "add learner 3");
    check(cluster.node(lid).propose_add_learner(4), "add learner 4");
    cluster.tick();
    cluster.tick();

    const std::set<NodeId> target = {0, 1, 2, 3, 4};
    check(cluster.node(lid).propose_config_change(target), "propose joint consensus");
    for (int i = 0; i < 6; ++i) cluster.tick();

    check(!cluster.node(lid).config().is_joint(), "joint finalized to C_new");
    check(cluster.node(lid).config().voters == target, "5 voters active");
    for (NodeId id : target) {
        check(cluster.node(id).config().voters == target, "all nodes agree on C_new");
    }

    (void)cluster.propose("SET cluster five");
    cluster.tick();
    cluster.tick();
    check(cluster.node(4).get_kv("cluster") == "five", "new voter replicates");
}

void test_membership_shrink_leader_stepdown() {
    RaftCluster cluster(3);
    check(cluster.run_until_leader(20), "elect");
    const NodeId old_leader = cluster.leader();

    std::set<NodeId> remaining;
    for (int i = 0; i < 3; ++i) {
        if (i != old_leader) remaining.insert(i);
    }
    check(cluster.node(old_leader).propose_config_change(remaining), "remove leader");
    for (int i = 0; i < 6; ++i) cluster.tick();

    check(cluster.node(old_leader).role() == Role::Follower, "removed leader steps down");
    check(cluster.node(old_leader).config().voters == remaining, "C_new committed");
}

void test_end_to_end() {
    RaftCluster cluster(3, 10, 5);
    check(cluster.run_until_leader(20), "elect");
    const NodeId lid = cluster.leader();

    for (int i = 0; i < 10; ++i) {
        (void)cluster.propose("SET key" + std::to_string(i) + " val" + std::to_string(i));
    }
    cluster.tick();
    cluster.tick();
    check(cluster.read_index(lid, "key9").value == "val9", "read_index sees key9");
    check(cluster.lease_read(lid, "key0").value == "val0", "lease_read sees key0");
    check(cluster.node(lid).take_snapshot(), "snapshot compacted");

    ClusterConfig cfg = cluster.node(lid).config();
    cfg.learners.insert(3);
    cluster.add_node(3, cfg, 25);
    check(cluster.node(lid).propose_add_learner(3), "add learner 3");
    cluster.tick();
    cluster.tick();
    check(cluster.node(3).get_kv("key5") == "val5", "learner caught up via snapshot");
    check(cluster.node(lid).propose_config_change({0, 1, 2, 3}), "expand to 4");
    for (int i = 0; i < 6; ++i) cluster.tick();
    check(cluster.node(lid).config().voters == std::set<NodeId>({0, 1, 2, 3}), "4 voters active");
}

}  // namespace archdesign::test
