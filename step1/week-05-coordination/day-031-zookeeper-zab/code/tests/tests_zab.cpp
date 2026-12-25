// tests_zab.cpp
//
// 验证 Zxid、ZAB 选举/广播/epoch fencing/恢复、ZNode/CAS、会话租约与一次性 Watch。

#include <algorithm>
#include <string>
#include <vector>

#include "test_support.hpp"

namespace archdesign::test {

void test_zxid_encoding() {
    const Zxid z1 = make_zxid(3, 42);
    check(zxid_epoch(z1) == 3, "epoch decoded");
    check(zxid_counter(z1) == 42, "counter decoded");
    check(make_zxid(4, 1) > make_zxid(3, 999999), "higher epoch wins ordering");
}

void test_zab_leader_election() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "leader elected");
    const NodeId lid = zk.leader();
    check(lid == 2, "tie breaks by highest node id");
    check(zk.node(lid).role() == ZabRole::Leading, "leader role");
    check(zk.node(lid).epoch() == 1, "epoch incremented");
    check(zk.node(0).role() == ZabRole::Following, "follower role");
}

void test_zab_atomic_broadcast() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);
    const ZkResult r = zk.create(sid, "/cfg", "v1");
    check(r.error == ZkError::Ok, "create ok");

    for (int i = 0; i < 3; ++i) {
        check(zk.node(i).tree().get_data("/cfg").data == "v1", "all replicas converged");
        check(zk.node(i).committed_zxid() == r.zxid, "committed zxid matches");
    }
}

void test_zab_epoch_fencing() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const std::uint32_t current_epoch = zk.node(zk.leader()).epoch();
    zk.node(0).set_epoch(current_epoch + 1);

    Proposal stale{make_zxid(current_epoch, 99),
                   Txn{TxnType::Create, "/stale", "bad", CreateMode::Persistent, -1, 0}};
    check(!zk.node(0).receive_proposal(current_epoch, stale), "stale epoch proposal rejected");
}

void test_zab_recovery_trunc_diff() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);
    check(zk.create(sid, "/base", "ok").error == ZkError::Ok, "base created");

    // 隔离 node0，注入一条未提交分叉事务；同时多数派继续写入。
    zk.isolate(0);
    Proposal uncommitted{
        make_zxid(1, 99),
        Txn{TxnType::Create, "/ghost", "should_trunc", CreateMode::Persistent, -1, 0}};
    zk.inject_uncommitted(0, uncommitted);
    check(zk.create(sid, "/committed", "yes").error == ZkError::Ok, "majority writes");

    zk.reconnect_all();
    check(zk.elect_leader(), "re-elect triggers recovery");
    check(zk.trunc_count() >= 1, "divergent tail truncated");
    check(zk.diff_count() >= 1, "missing committed entries diffed");
    check(zk.node(0).tree().exists("/ghost").error == ZkError::NoNode, "ghost removed");
    check(zk.node(0).tree().get_data("/committed").data == "yes", "committed recovered");
}

void test_znode_crud_and_cas() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);

    check(zk.create(sid, "/item", "a").error == ZkError::Ok, "create");
    check(zk.create(sid, "/item", "dup").error == ZkError::NodeExists, "duplicate rejected");

    const ZkResult bad = zk.set_data("/item", "b", 5);
    check(bad.error == ZkError::BadVersion, "CAS rejects wrong version");

    const ZkResult ok = zk.set_data("/item", "b", 0);
    check(ok.error == ZkError::Ok && ok.stat.version == 1, "CAS increments version exactly once");

    check(zk.del("/item", 0).error == ZkError::BadVersion, "delete checks version");
    check(zk.del("/item", 1).error == ZkError::Ok, "delete succeeds");
    check(zk.get_data("/item").error == ZkError::NoNode, "node deleted");
}

void test_sequential_nodes() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);
    check(zk.create(sid, "/lock", "", CreateMode::Persistent).error == ZkError::Ok, "parent");

    const ZkResult r1 = zk.create(sid, "/lock/n-", "1", CreateMode::PersistentSequential);
    const ZkResult r2 = zk.create(sid, "/lock/n-", "2", CreateMode::PersistentSequential);
    check(r1.path == "/lock/n-0000000000", "first seq path");
    check(r2.path == "/lock/n-0000000001", "second seq path");
}

void test_ephemeral_no_children() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);
    check(zk.create(sid, "/ephem", "x", CreateMode::Ephemeral).error == ZkError::Ok, "ephem");
    const ZkResult child = zk.create(sid, "/ephem/child", "y", CreateMode::Persistent);
    check(child.error == ZkError::NoChildrenForEphemerals, "ephemeral cannot have children");
}

void test_session_heartbeat_and_expire() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(100, 0);
    check(zk.create(sid, "/worker-1", "alive", CreateMode::Ephemeral).error == ZkError::Ok,
          "ephemeral created");

    check(zk.heartbeat(sid, 60), "heartbeat renews lease");
    check(zk.advance_time(120).empty(), "still alive at 120ms");

    const auto expired = zk.advance_time(160);
    check(expired.size() == 1 && expired[0] == sid, "session expired at 160ms");
    for (int i = 0; i < 3; ++i) {
        check(zk.node(i).tree().exists("/worker-1").error == ZkError::NoNode,
              "ephemeral deleted on all replicas");
    }
}

void test_watch_data_one_shot() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);
    check(zk.create(sid, "/cfg", "v1").error == ZkError::Ok, "create");

    check(zk.get_data("/cfg", 101).data == "v1", "register data watch");
    check(zk.set_data("/cfg", "v2").error == ZkError::Ok, "first update");
    check(zk.set_data("/cfg", "v3").error == ZkError::Ok, "second update");

    const auto events = zk.poll_watches(101);
    check(events.size() == 1, "one-shot watch fires only once");
    check(events[0].type == WatchEventType::NodeDataChanged, "event type");
    check(zk.poll_watches(101).empty(), "inbox drained");
}

void test_watch_exists_create_delete() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);

    check(zk.exists("/flag", 201).error == ZkError::NoNode, "watch missing node");
    check(zk.create(sid, "/flag", "on").error == ZkError::Ok, "create triggers watch");
    auto e1 = zk.poll_watches(201);
    check(e1.size() == 1 && e1[0].type == WatchEventType::NodeCreated, "NodeCreated fired");

    check(zk.exists("/flag", 201).error == ZkError::Ok, "re-register watch");
    check(zk.del("/flag").error == ZkError::Ok, "delete triggers watch");
    auto e2 = zk.poll_watches(201);
    check(e2.size() == 1 && e2[0].type == WatchEventType::NodeDeleted, "NodeDeleted fired");
}

void test_watch_children_changed() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId sid = zk.open_session(1000, 0);
    check(zk.create(sid, "/svc", "").error == ZkError::Ok, "parent");

    auto [err, kids] = zk.get_children("/svc", 301);
    check(err == ZkError::Ok && kids.empty(), "watch empty children");
    check(zk.create(sid, "/svc/a", "1").error == ZkError::Ok, "add child a");
    check(zk.create(sid, "/svc/b", "2").error == ZkError::Ok, "add child b");

    auto events = zk.poll_watches(301);
    check(events.size() == 1 && events[0].type == WatchEventType::NodeChildrenChanged,
          "children watch fires once");
}

void test_leader_election_recipe() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId s1 = zk.open_session(100, 0);
    const SessionId s2 = zk.open_session(100, 0);
    check(zk.create(s1, "/election", "").error == ZkError::Ok, "election root");

    const ZkResult n1 = zk.create(s1, "/election/cand-", "a", CreateMode::EphemeralSequential);
    const ZkResult n2 = zk.create(s2, "/election/cand-", "b", CreateMode::EphemeralSequential);
    check(n1.path < n2.path, "cand 0 is leader");

    // 候选者 2 只 watch 前一个节点 n1（避免羊群效应）。
    check(zk.exists(n1.path, 902).error == ZkError::Ok, "watch predecessor");
    check(zk.heartbeat(s2, 80), "s2 keeps alive");
    (void)zk.advance_time(110);  // s1 过期，n1 自动删除

    const auto events = zk.poll_watches(902);
    check(events.size() == 1 && events[0].type == WatchEventType::NodeDeleted,
          "successor notified of predecessor expiry");
    auto [err, kids] = zk.get_children("/election");
    check(err == ZkError::Ok && kids.size() == 1 && kids[0] == "cand-0000000001",
          "cand 1 promoted to leader");
}

void test_end_to_end() {
    ZabCluster zk(3);
    check(zk.elect_leader(), "elect");
    const SessionId s1 = zk.open_session(100, 0);
    check(zk.create(s1, "/app", "init").error == ZkError::Ok, "app root");
    check(zk.create(s1, "/app/node-", "ep", CreateMode::EphemeralSequential).error == ZkError::Ok,
          "ephemeral seq");
    check(zk.get_children("/app", 77).second.size() == 1, "watch app children");

    check(zk.set_data("/app", "v2", 0).stat.version == 1, "cas update");
    check(zk.close_session(s1), "close session");
    check(zk.poll_watches(77).size() == 1, "child watch fired on session close");
    check(zk.get_children("/app").second.empty(), "ephemeral cleaned");
    check(zk.node(1).tree().get_data("/app").data == "v2", "follower matches");
}

}  // namespace archdesign::test
