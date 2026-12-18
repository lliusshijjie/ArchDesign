#include "lab_scenarios.hpp"
#include "reliable_pipeline.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

}  // namespace

int runHealthyE2ePipelineScenario()
{
    std::cout << "=== Scenario 1: healthy_e2e_pipeline ===\n";

    ReliablePipeline pipe(/*delivery_limit=*/2);
    pipe.addTopicBinding("order.*.paid");
    pipe.registerConsumer("c1", 2);
    IdempotentAccountStore store;

    require(pipe.publish(PipelineMessage{"e1", "order.eu.paid", "alice", 120}, true) ==
                PublishStatus::kConfirmed,
            "order.eu.paid routed and quorum-confirmed");
    require(pipe.publish(PipelineMessage{"e2", "order.us.paid", "alice", 80}, true) ==
                PublishStatus::kConfirmed,
            "order.us.paid routed and quorum-confirmed");
    require(pipe.publish(PipelineMessage{"bad-route", "audit.unknown", "alice", 999}, true) ==
                PublishStatus::kReturnedUnroutable,
            "unroutable mandatory returns without charging account");

    LabDelivery d;
    while (pipe.deliverNext(d)) {
        store.applyCredit(d.msg.msg_id, d.msg.account, d.msg.amount);
        require(pipe.ack(d.consumer_id, d.delivery_tag), "manual ACK replicates to quorum");
    }

    require(store.balance("alice") == 200 && pipe.returnedCount() == 1 &&
                pipe.readyCount() == 0 && pipe.totalUnackedCount() == 0,
            "exact ledger balance=200 and unroutable returned");
    std::cout << "[healthy e2e] alice=" << store.balance("alice")
              << " returned=" << pipe.returnedCount() << "\n";
    std::cout << "PASS: Scenario 1 verified routing, confirms, quorum, and manual ACK.\n";
    return 0;
}

int runPublisherDisconnectIndoubtIdempotentScenario()
{
    std::cout << "=== Scenario 2: publisher_disconnect_indoubt_idempotent ===\n";

    ReliablePipeline pipe(/*delivery_limit=*/2);
    pipe.addTopicBinding("order.#");
    pipe.registerConsumer("c1", 2);
    IdempotentAccountStore store;

    require(pipe.publish(PipelineMessage{"p1", "order.eu.paid", "alice", 50}, true, false) ==
                PublishStatus::kConfirmed,
            "p1 confirmed cleanly");
    // p2 已写入 Quorum 多数派，但在 Confirm 回传前连接中断（IN_DOUBT）。
    require(pipe.publish(PipelineMessage{"p2", "order.eu.paid", "alice", 75}, true, true) ==
                PublishStatus::kInDoubtDisconnected,
            "p2 persisted on quorum but publisher lost confirm on disconnect");

    const auto in_doubt = pipe.reconnectPublisher();
    require(in_doubt.size() == 1 && in_doubt[0].msg_id == "p2", "in-doubt list contains p2");
    for (const auto& m : in_doubt) {
        require(pipe.publish(m, true, false) == PublishStatus::kConfirmed, "replay p2 confirmed");
    }

    // 队列里此时有 p1, p2, p2(重复)；消费端幂等账本保证只记账一次。
    LabDelivery d;
    while (pipe.deliverNext(d)) {
        store.applyCredit(d.msg.msg_id, d.msg.account, d.msg.amount);
        require(pipe.ack(d.consumer_id, d.delivery_tag), "ACK all deliveries");
    }

    require(store.balance("alice") == 125 && store.appliedCount() == 2 && store.dedupSkips() == 1,
            "idempotent consumer prevents duplicate credit from in-doubt replay");
    std::cout << "[publisher disconnect] alice=" << store.balance("alice")
              << " applied=" << store.appliedCount()
              << " dedup_skips=" << store.dedupSkips() << "\n";
    std::cout << "PASS: Scenario 2 verified in-doubt publisher replay + consumer idempotency.\n";
    return 0;
}

int runConsumerCrashAndLeaderFailoverScenario()
{
    std::cout << "=== Scenario 3: consumer_crash_and_leader_failover ===\n";

    ReliablePipeline pipe(/*delivery_limit=*/3);
    pipe.addTopicBinding("order.#");
    pipe.registerConsumer("c-crash", 1);
    pipe.registerConsumer("c-healthy", 1);
    IdempotentAccountStore store;

    require(pipe.publish(PipelineMessage{"q1", "order.ap.paid", "bob", 300}, true) ==
                PublishStatus::kConfirmed,
            "q1 confirmed across quorum");

    // c-crash 取走 q1 并完成业务入账 (+300)，但在发 ACK 前与 Quorum Leader 节点 0 同时崩溃！
    LabDelivery d1;
    require(pipe.deliverNext(d1) && d1.consumer_id == "c-crash", "c-crash receives q1");
    require(store.applyCredit(d1.msg.msg_id, d1.msg.account, d1.msg.amount), "first credit applied");

    const int old_leader = pipe.leaderId();
    pipe.disconnectConsumer("c-crash");
    pipe.crashQuorumNode(old_leader);

    require(pipe.leaderId() != old_leader && pipe.currentTerm() == 2 && pipe.aliveQuorumNodes() == 2,
            "quorum elected new leader in term 2 with 2/3 alive");

    // 健康消费者 c-healthy 收到重投的 q1（redelivered=true），幂等跳过重复写入并成功 ACK。
    LabDelivery d2;
    require(pipe.deliverNext(d2) && d2.consumer_id == "c-healthy" &&
                d2.msg.msg_id == "q1" && d2.msg.redelivered,
            "q1 redelivered on new leader");
    require(!store.applyCredit(d2.msg.msg_id, d2.msg.account, d2.msg.amount),
            "idempotent ledger skips duplicate credit");
    require(pipe.ack("c-healthy", d2.delivery_tag), "ACK succeeds with 2/3 majority");

    // 再崩溃 1 个节点（仅剩 1/3 在线，失去多数派）-> 拒绝新发布，绝不假确认。
    pipe.crashQuorumNode(pipe.leaderId());
    require(pipe.aliveQuorumNodes() == 1, "only 1/3 alive");
    require(pipe.publish(PipelineMessage{"q2", "order.ap.paid", "bob", 100}, true) ==
                PublishStatus::kRejectedNoQuorum,
            "minority refuses publish and confirm");

    require(store.balance("bob") == 300 && store.dedupSkips() == 1, "exact balance=300");
    std::cout << "[crash+failover] new_term=" << pipe.currentTerm()
              << " bob=" << store.balance("bob")
              << " dedup_skips=" << store.dedupSkips()
              << " minority_status=REJECTED_NO_QUORUM\n";
    std::cout << "PASS: Scenario 3 verified consumer crash + leader failover + minority rejection.\n";
    return 0;
}

int runPoisonDlqAndSlowConsumerIsolationScenario()
{
    std::cout << "=== Scenario 4: poison_dlq_and_slow_consumer_isolation ===\n";

    ReliablePipeline pipe(/*delivery_limit=*/2);
    pipe.addTopicBinding("order.#");
    pipe.registerConsumer("c-slow", 1);
    pipe.registerConsumer("c-fast", 2);
    IdempotentAccountStore store;

    require(pipe.publish(PipelineMessage{"poison-1", "order.eu.paid", "carol", 999, /*poison=*/true}) ==
                PublishStatus::kConfirmed,
            "poison confirmed by quorum");
    for (int i = 1; i <= 6; ++i) {
        require(pipe.publish(PipelineMessage{"good-" + std::to_string(i), "order.eu.paid", "carol", 50}) ==
                    PublishStatus::kConfirmed,
                "healthy message confirmed");
    }

    // 模拟 c-slow 始终持有 1 条在途不放，只有 c-fast 快速处理与 ACK，毒丸达 delivery_limit=2 后进 DLQ。
    bool slow_holding = false;
    LabDelivery slow_held;

    for (int step = 0; step < 30; ++step) {
        LabDelivery d;
        while (pipe.deliverNext(d)) {
            if (d.consumer_id == "c-slow") {
                slow_holding = true;
                slow_held = d;
                continue;
            }
            if (d.msg.poison) {
                require(pipe.nack(d.consumer_id, d.delivery_tag, /*requeue=*/true), "nack poison");
            } else {
                store.applyCredit(d.msg.msg_id, d.msg.account, d.msg.amount);
                require(pipe.ack(d.consumer_id, d.delivery_tag), "fast ack");
            }
        }
        // 每隔 4 轮才让慢消费者处理完手上这 1 条，体现 prefetch=1 背压下快消费者接管绝大部分流量。
        if (slow_holding && (step % 4 == 3 || (pipe.readyCount() == 0 && pipe.totalUnackedCount() == 1))) {
            if (slow_held.msg.poison) {
                require(pipe.nack("c-slow", slow_held.delivery_tag, /*requeue=*/true), "slow nack poison");
            } else {
                store.applyCredit(slow_held.msg.msg_id, slow_held.msg.account, slow_held.msg.amount);
                require(pipe.ack("c-slow", slow_held.delivery_tag), "slow ack");
            }
            slow_holding = false;
        }
        if (pipe.readyCount() == 0 && pipe.totalUnackedCount() == 0) {
            break;
        }
    }

    const auto slow_st = pipe.consumerStats("c-slow");
    const auto fast_st = pipe.consumerStats("c-fast");
    require(slow_st.peak_unacked <= 1 && fast_st.peak_unacked <= 2,
            "both consumers strictly respect prefetch limits");
    require(pipe.dlq().size() == 1 && pipe.dlq()[0].msg.msg_id == "poison-1" &&
                pipe.dlq()[0].reason == "delivery_limit",
            "poison message isolated to DLQ after delivery_limit=2");
    require(store.balance("carol") == 300 && store.appliedCount() == 6 &&
                pipe.readyCount() == 0 && pipe.totalUnackedCount() == 0,
            "all 6 healthy messages applied cleanly (carol=300)");

    std::cout << "[poison+prefetch] slow_peak=" << slow_st.peak_unacked
              << " slow_acked=" << slow_st.acked
              << " fast_acked=" << fast_st.acked
              << " dlq=" << pipe.dlq().size() << "(" << pipe.dlq()[0].reason << ")"
              << " carol=" << store.balance("carol") << "\n";
    std::cout << "PASS: Scenario 4 verified poison isolation to DLQ and prefetch backpressure.\n";
    return 0;
}

int runAllScenarios()
{
    if (runHealthyE2ePipelineScenario() != 0) {
        return 1;
    }
    if (runPublisherDisconnectIndoubtIdempotentScenario() != 0) {
        return 1;
    }
    if (runConsumerCrashAndLeaderFailoverScenario() != 0) {
        return 1;
    }
    if (runPoisonDlqAndSlowConsumerIsolationScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 035 SCENARIOS PASSED\n";
    return 0;
}
