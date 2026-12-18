#include "quorum_scenarios.hpp"
#include "quorum_cluster.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runQuorumReplicateAndConfirmScenario()
{
    std::cout << "=== Scenario 1: quorum_replicate_and_confirm ===\n";

    QuorumCluster cluster;
    require(cluster.publish("q1", "order-1") == QuorumWriteStatus::kConfirmed, "q1 confirmed");
    require(cluster.publish("q2", "order-2") == QuorumWriteStatus::kConfirmed, "q2 confirmed");

    // 3 个节点都收到相同 Raft 日志与提交位点，状态机 FIFO 长度均为 2。
    for (int id = 0; id < 3; ++id) {
        const auto& n = cluster.node(id);
        require(n.commit_index == 2 && n.fifo_queue.size() == 2, "all 3 replicas synced");
    }

    // 消费并 ACK 第 1 条也会复制到多数派日志。
    QuorumMsg popped;
    require(cluster.consumeAndAck(popped) && popped.msg_id == "q1", "consume and ACK q1");
    for (int id = 0; id < 3; ++id) {
        const auto& n = cluster.node(id);
        require(n.commit_index == 3 && n.fifo_queue.size() == 1 &&
                    n.fifo_queue.front().msg_id == "q2" && n.acked_ids.count("q1") == 1,
                "ACK replicated across all replicas");
    }

    std::cout << "[quorum 3/3] commit_index=3 remaining_fifo=" << cluster.leaderQueueDepth() << "\n";
    std::cout << "PASS: Scenario 1 verified majority replication for both publish and consumer ACK.\n";
    return 0;
}

int runLeaderFailoverNoLossScenario()
{
    std::cout << "=== Scenario 2: leader_failover_no_loss ===\n";

    QuorumCluster cluster;
    const int old_leader = cluster.leaderId();
    require(cluster.publish("m1", "v1") == QuorumWriteStatus::kConfirmed, "confirm m1");
    require(cluster.publish("m2", "v2") == QuorumWriteStatus::kConfirmed, "confirm m2");
    require(cluster.publish("m3", "v3") == QuorumWriteStatus::kConfirmed, "confirm m3");

    // 注入一条“刚写到旧 Leader、还没来得及复制到多数派（也未回 confirm）”的条目。
    require(cluster.injectUncommittedOnLeader("unconfirmed-m4", "v4"), "inject uncommitted");
    require(cluster.node(old_leader).log.size() == 4 &&
                cluster.node(old_leader).commit_index == 3,
            "old leader has 1 uncommitted entry");

    // 旧 Leader 崩溃，剩余 2/3 节点仍构成多数派并选出新 Leader。
    cluster.crashNode(old_leader);
    require(cluster.electLeader(), "new leader elected with 2/3 majority");
    const int new_leader = cluster.leaderId();
    require(new_leader != old_leader && cluster.currentTerm() == 2,
            "new leader elected in term 2");

    // 全部 3 条已确认消息零丢失，未确认的 m4 不会虚假出现。
    std::vector<std::string> consumed;
    QuorumMsg msg;
    while (cluster.consumeAndAck(msg)) {
        consumed.push_back(msg.msg_id);
    }
    require(consumed == std::vector<std::string>({"m1", "m2", "m3"}),
            "all 3 confirmed messages survive failover; uncommitted entry not leaked");

    // 旧 Leader 重启恢复后，其多余未提交日志被截断并与新 Leader 日志对齐。
    cluster.recoverNode(old_leader);
    require(cluster.node(old_leader).log.size() == cluster.node(new_leader).log.size() &&
                cluster.node(old_leader).fifo_queue.empty(),
            "recovered old leader truncates diverged tail and syncs ACKs");

    std::cout << "[failover] old_leader=" << old_leader << " -> new_leader=" << new_leader
              << " term=" << cluster.currentTerm()
              << " survived=" << consumed.size() << "/3\n";
    std::cout << "PASS: Scenario 2 verified zero loss for confirmed entries and tail truncation.\n";
    return 0;
}

int runMinorityBlocksWritesScenario()
{
    std::cout << "=== Scenario 3: minority_blocks_writes ===\n";

    QuorumCluster cluster;
    require(cluster.publish("init-1", "ok") == QuorumWriteStatus::kConfirmed, "initial write confirmed");

    // 连续宕机 2 个节点（仅剩 1/3 在线，丢失多数派）-> 宁可拒绝也不假确认！
    cluster.crashNode(1);
    cluster.crashNode(2);
    require(cluster.aliveCount() == 1, "only 1/3 alive");
    const QuorumWriteStatus minority_res = cluster.publish("lost-if-acked", "bad");
    require(minority_res == QuorumWriteStatus::kNoQuorum,
            "minority (1/3) refuses write and never emits false confirm");
    require(cluster.leaderQueueDepth() == 1, "queue did not commit unquorumed write");

    // 恢复 node 1（2/3 恢复多数派）-> 自动对齐日志并恢复写入确认。
    cluster.recoverNode(1);
    require(cluster.aliveCount() == 2 && cluster.electLeader(), "quorum restored at 2/3");
    require(cluster.publish("after-heal", "ok") == QuorumWriteStatus::kConfirmed,
            "writes resume and confirm once majority is back");
    require(cluster.node(1).fifo_queue.size() == 2 &&
                cluster.node(1).fifo_queue[0].msg_id == "init-1" &&
                cluster.node(1).fifo_queue[1].msg_id == "after-heal",
            "healed follower caught up init-1 and after-heal");

    std::cout << "[minority 1/3] status=" << quorumWriteStatusName(minority_res)
              << " -> heal to 2/3 -> status=CONFIRMED fifo_depth=" << cluster.leaderQueueDepth() << "\n";
    std::cout << "PASS: Scenario 3 verified CP safety under minority loss and quorum recovery.\n";
    return 0;
}

int runAllScenarios()
{
    if (runQuorumReplicateAndConfirmScenario() != 0) {
        return 1;
    }
    if (runLeaderFailoverNoLossScenario() != 0) {
        return 1;
    }
    if (runMinorityBlocksWritesScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 033 SCENARIOS PASSED\n";
    return 0;
}
