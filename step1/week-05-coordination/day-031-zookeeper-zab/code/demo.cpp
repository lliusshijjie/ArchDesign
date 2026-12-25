// demo.cpp
//
// 演示 ZAB 选举/广播、临时顺序节点选主配方（无羊群效应）与恢复阶段。

#include <iostream>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    ZabCluster zk(3);
    std::cout << "== 1. ZAB 选主与原子广播 ==\n";
    (void)zk.elect_leader();
    const SessionId s1 = zk.open_session(100, 0);
    const SessionId s2 = zk.open_session(100, 0);
    std::cout << "  leader=" << zk.leader() << ", epoch=" << zk.node(zk.leader()).epoch() << "\n";
    (void)zk.create(s1, "/election", "");
    const ZkResult c1 = zk.create(s1, "/election/cand-", "w1", CreateMode::EphemeralSequential);
    const ZkResult c2 = zk.create(s2, "/election/cand-", "w2", CreateMode::EphemeralSequential);
    std::cout << "  created " << c1.path << " and " << c2.path << "\n\n";

    std::cout << "== 2. 临时节点 + 一次性 Watch 交接 ==\n";
    (void)zk.exists(c1.path, 2002);
    (void)zk.heartbeat(s2, 80);
    const auto expired = zk.advance_time(120);
    const auto events = zk.poll_watches(2002);
    std::cout << "  expired sessions=" << expired.size()
              << ", watch events=" << events.size()
              << ", remaining=" << zk.get_children("/election").second.size() << "\n\n";

    std::cout << "== 3. 节点分叉恢复（TRUNC + DIFF） ==\n";
    zk.isolate(0);
    zk.inject_uncommitted(
        0, Proposal{make_zxid(1, 999),
                    Txn{TxnType::Create, "/ghost", "bad", CreateMode::Persistent, -1, 0}});
    (void)zk.create(s2, "/committed", "good");
    zk.reconnect_all();
    (void)zk.elect_leader();
    std::cout << "  trunc_count=" << zk.trunc_count() << ", diff_count=" << zk.diff_count()
              << ", node0 has /ghost="
              << (zk.node(0).tree().exists("/ghost").error == ZkError::Ok ? "yes" : "no")
              << ", node0 /committed=" << zk.node(0).tree().get_data("/committed").data << "\n";
}

}  // namespace archdesign::test
