// demo.cpp
//
// 演示 ReadIndex、LeaseRead、Snapshot/InstallSnapshot 与 3->5 成员变更。

#include <iostream>
#include <set>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    RaftCluster cluster(3, 10, 5);
    (void)cluster.run_until_leader(20);
    const NodeId lid = cluster.leader();

    std::cout << "== 1. 线性一致读：ReadIndex vs LeaseRead ==\n";
    (void)cluster.propose("SET balance 100");
    cluster.tick();
    cluster.reset_counters();

    const ReadResult r1 = cluster.read_index(lid, "balance");
    const std::uint64_t r1_rpcs = cluster.read_rpc_count();
    cluster.reset_counters();
    const ReadResult r2 = cluster.lease_read(lid, "balance");
    const std::uint64_t r2_rpcs = cluster.read_rpc_count();
    std::cout << "  ReadIndex: val=" << r1.value << ", rpcs=" << r1_rpcs << "\n"
              << "  LeaseRead: val=" << r2.value << ", rpcs=" << r2_rpcs << "\n\n";

    std::cout << "== 2. 快照压缩 + InstallSnapshot 追赶 ==\n";
    const NodeId lag = (lid + 1) % 3;
    cluster.isolate(lag);
    for (int i = 0; i < 10; ++i) {
        (void)cluster.propose("SET k" + std::to_string(i) + " v" + std::to_string(i));
    }
    cluster.tick();
    cluster.tick();
    (void)cluster.node(lid).take_snapshot();
    cluster.reconnect_all();
    cluster.reset_counters();
    cluster.tick();
    std::cout << "  snapshot_rpc_count=" << cluster.snapshot_rpc_count()
              << ", lag snapshot_index=" << cluster.node(lag).snapshot_index()
              << ", lag k9=" << cluster.node(lag).get_kv("k9").value_or("<missing>") << "\n\n";

    std::cout << "== 3. Joint Consensus 3 -> 5 扩容 ==\n";
    ClusterConfig cfg = cluster.node(lid).config();
    cfg.learners = {3, 4};
    cluster.add_node(3, cfg, 25);
    cluster.add_node(4, cfg, 26);
    (void)cluster.node(lid).propose_add_learner(3);
    (void)cluster.node(lid).propose_add_learner(4);
    cluster.tick();
    cluster.tick();
    (void)cluster.node(lid).propose_config_change({0, 1, 2, 3, 4});
    for (int i = 0; i < 6; ++i) cluster.tick();
    std::cout << "  voters=" << cluster.node(lid).config().voters.size()
              << ", joint=" << (cluster.node(lid).config().is_joint() ? "true" : "false") << "\n";
}

}  // namespace archdesign::test
