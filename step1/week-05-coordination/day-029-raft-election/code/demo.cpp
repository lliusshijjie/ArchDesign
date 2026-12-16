// demo.cpp
//
// 选举、日志复制、commit、分区、追赶。

#include <iostream>
#include <string>

#include "tests/test_support.hpp"

namespace archdesign::test {

void run_demo() {
    RaftCluster cluster(3);
    std::cout << "== 1. 选举 ==\n";
    (void)cluster.run_until_leader(20);
    const NodeId leader = cluster.leader();
    std::cout << "  leader=" << leader << "，term=" << cluster.node(leader).term()
              << "，leader_count=" << cluster.leader_count() << "\n\n";

    std::cout << "== 2. 日志复制/提交 ==\n";
    (void)cluster.propose("a");
    (void)cluster.propose("b");
    cluster.tick();
    cluster.tick();
    for (int i = 0; i < 3; ++i) {
        std::cout << "  node" << i << " last=" << cluster.node(i).last_log_index()
                  << " commit=" << cluster.node(i).commit_index() << "\n";
    }

    std::cout << "\n== 3. 隔离 leader，多数派选新 leader ==\n";
    cluster.isolate(leader);
    NodeId new_leader = -1;
    for (int i = 0; i < 20 && new_leader < 0; ++i) {
        cluster.tick();
        for (NodeId id = 0; id < 3; ++id) {
            if (id != leader && cluster.node(id).role() == Role::Leader) new_leader = id;
        }
    }
    std::cout << "  new leader=" << new_leader << "，term="
              << cluster.node(new_leader).term() << "（旧 leader 无法提交）\n";

    std::cout << "\n== 4. 重新连通，旧 leader 追赶 ==\n";
    cluster.reconnect_all();
    (void)cluster.node(new_leader).propose("c");
    cluster.tick();
    cluster.tick();
    std::cout << "  node" << leader << " last=" << cluster.node(leader).last_log_index()
              << " commit=" << cluster.node(leader).commit_index() << "\n";
}

}  // namespace archdesign::test
