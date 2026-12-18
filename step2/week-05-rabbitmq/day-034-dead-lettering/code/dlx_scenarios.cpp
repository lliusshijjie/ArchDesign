#include "dlx_scenarios.hpp"
#include "dlx_broker.hpp"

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

int runDeliveryLimitPoisonIsolationScenario()
{
    std::cout << "=== Scenario 1: delivery_limit_poison_isolation ===\n";

    DlxBroker broker;
    broker.declareExchange("orders.ex");
    broker.declareExchange("orders.dlx");
    broker.declareQueue("orders.dlq");
    broker.declareQueue("orders.q", QueuePolicy{
        /*delivery_limit=*/3,
        /*dlx_exchange=*/"orders.dlx",
        /*dlx_routing_key=*/"orders.dead",
        /*message_ttl_ms=*/0
    });
    broker.bindQueue("orders.ex", "orders.q", "order");
    broker.bindQueue("orders.dlx", "orders.dlq", "orders.dead");

    // 1 条毒丸消息排在 5 条健康消息之前。
    broker.publish("orders.ex", "order", "poison-1", "BAD_JSON");
    for (int i = 1; i <= 5; ++i) {
        broker.publish("orders.ex", "order", "good-" + std::to_string(i), "VALID");
    }

    int poison_attempts = 0;
    DlxDelivery d;
    while (broker.deliver("orders.q", d)) {
        if (d.msg.payload == "BAD_JSON") {
            ++poison_attempts;
            // 哪怕每次都传 requeue=true，第 3 次（delivery_limit=3）后也会被隔离进 DLQ。
            require(broker.nack(d.tag, /*requeue=*/true), "nack poison");
        } else {
            require(broker.ack(d.tag), "ack healthy");
        }
    }

    const auto dlq = broker.peekQueue("orders.dlq");
    require(poison_attempts == 3, "poison retried exactly delivery_limit=3 times");
    require(broker.ackedCount() == 5 && broker.queueDepth("orders.q") == 0,
            "all 5 healthy messages processed and acked after poison eviction");
    require(dlq.size() == 1 && dlq[0].msg_id == "poison-1" &&
                dlq[0].x_death.size() == 1 &&
                dlq[0].x_death[0].queue == "orders.q" &&
                dlq[0].x_death[0].reason == "delivery_limit" &&
                dlq[0].x_death[0].count == 1,
            "poison routed to DLQ with x-death(reason=delivery_limit)");

    std::cout << "[poison isolation] poison_attempts=" << poison_attempts
              << " healthy_acked=" << broker.ackedCount()
              << " dlq_depth=" << dlq.size()
              << " reason=" << dlq[0].x_death[0].reason << "\n";
    std::cout << "PASS: Scenario 1 verified delivery-limit isolates poison while healthy messages progress.\n";
    return 0;
}

int runNackRejectAndTtlDlxScenario()
{
    std::cout << "=== Scenario 2: nack_reject_and_ttl_dlx ===\n";

    DlxBroker broker;
    broker.declareExchange("work.ex");
    broker.declareExchange("work.dlx");
    broker.declareQueue("work.dlq");
    broker.declareQueue("work.q", QueuePolicy{
        /*delivery_limit=*/5,
        /*dlx_exchange=*/"work.dlx",
        /*dlx_routing_key=*/"work.dead",
        /*message_ttl_ms=*/100
    });
    broker.bindQueue("work.ex", "work.q", "task");
    broker.bindQueue("work.dlx", "work.dlq", "work.dead");

    // 1. nack(requeue=false) 在首次投递即立刻死信（reason="rejected"），无需等待 delivery_limit=5。
    broker.publish("work.ex", "task", "bad-schema", "bad", /*now_ms=*/0);
    DlxDelivery d;
    require(broker.deliver("work.q", d), "deliver bad-schema");
    require(broker.nack(d.tag, /*requeue=*/false, /*now_ms=*/10), "reject without requeue");

    // 2. 未被消费的消息在队列内停留超过 100ms TTL 后自动过期死信（reason="expired"）。
    broker.publish("work.ex", "task", "stale-task", "old", /*now_ms=*/20);
    require(broker.expireMessages("work.q", /*now_ms=*/110) == 0, "not expired yet at 90ms age");
    require(broker.expireMessages("work.q", /*now_ms=*/125) == 1, "expired at 105ms age");

    const auto dlq = broker.peekQueue("work.dlq");
    require(dlq.size() == 2, "both rejected and expired landed in DLQ");
    require(dlq[0].msg_id == "bad-schema" && dlq[0].x_death[0].reason == "rejected",
            "nack(requeue=false) records rejected");
    require(dlq[1].msg_id == "stale-task" && dlq[1].x_death[0].reason == "expired",
            "TTL expiration records expired");

    std::cout << "[dlq] item0=" << dlq[0].msg_id << "(" << dlq[0].x_death[0].reason << ")"
              << " item1=" << dlq[1].msg_id << "(" << dlq[1].x_death[0].reason << ")\n";
    std::cout << "PASS: Scenario 2 verified immediate reject and TTL expiration dead-lettering.\n";
    return 0;
}

int runXDeathHistoryAndDlxLoopGuardScenario()
{
    std::cout << "=== Scenario 3: x_death_history_and_dlx_loop_guard ===\n";

    // A. 多跳死信历史：orders.q (delivery_limit=1) -> retry.q (TTL=50ms) -> orders.dlq。
    {
        DlxBroker broker;
        broker.declareExchange("ex");
        broker.declareExchange("retry.dlx");
        broker.declareExchange("final.dlx");
        broker.declareQueue("orders.dlq");
        broker.declareQueue("retry.q", QueuePolicy{0, "final.dlx", "dead", 50});
        broker.declareQueue("orders.q", QueuePolicy{1, "retry.dlx", "retry", 0});

        broker.bindQueue("ex", "orders.q", "k");
        broker.bindQueue("retry.dlx", "retry.q", "retry");
        broker.bindQueue("final.dlx", "orders.dlq", "dead");

        broker.publish("ex", "k", "m1", "body", 0);
        DlxDelivery d;
        require(broker.deliver("orders.q", d), "deliver from orders.q");
        require(broker.nack(d.tag, true, 10), "hits delivery_limit=1 -> retry.q");
        require(broker.queueDepth("retry.q") == 1, "landed in retry.q");

        require(broker.expireMessages("retry.q", 65) == 1, "TTL expired in retry.q -> orders.dlq");
        const auto dlq = broker.peekQueue("orders.dlq");
        require(dlq.size() == 1 && dlq[0].x_death.size() == 2 &&
                    dlq[0].x_death[0].queue == "orders.q" &&
                    dlq[0].x_death[0].reason == "delivery_limit" &&
                    dlq[0].x_death[1].queue == "retry.q" &&
                    dlq[0].x_death[1].reason == "expired",
                "x-death preserves multi-hop dead-letter history");
        std::cout << "[multi-hop x-death] hops=" << dlq[0].x_death.size()
                  << " (" << dlq[0].x_death[0].queue << ":" << dlq[0].x_death[0].reason
                  << " -> " << dlq[0].x_death[1].queue << ":" << dlq[0].x_death[1].reason << ")\n";
    }

    // B. 自动死信循环保护：qA (TTL=10ms) -> dlx -> qB (TTL=10ms) -> dlx -> qA。
    // 第 1 次从 qA 过期可正常转入 qB（qB 不在 x-death 中）；
    // 第 2 次从 qB 过期试图回到 qA 时，发现 qA 已在 x-death 的自动死信历史中，立即丢弃断环！
    {
        DlxBroker broker;
        broker.declareExchange("cycle.ex");
        broker.declareQueue("qA", QueuePolicy{0, "cycle.ex", "toB", 10});
        broker.declareQueue("qB", QueuePolicy{0, "cycle.ex", "toA", 10});
        broker.bindQueue("cycle.ex", "qA", "toA");
        broker.bindQueue("cycle.ex", "qB", "toB");

        broker.publish("cycle.ex", "toA", "cycle-msg", "x", 0);
        require(broker.expireMessages("qA", 15) == 1, "first expiration leaves qA for qB");
        require(broker.queueDepth("qA") == 0 && broker.queueDepth("qB") == 1 &&
                    broker.dlxLoopDropsCount() == 0,
                "first hop entered qB with x-death=[qA]");
        require(broker.expireMessages("qB", 30) == 1, "second expiration from qB triggers loop guard");
        require(broker.queueDepth("qA") == 0 && broker.queueDepth("qB") == 0 &&
                    broker.dlxLoopDropsCount() == 1,
                "automatic DLX cycle qA->qB->qA broken by dropping message");
        std::cout << "[dlx loop guard] qA_depth=" << broker.queueDepth("qA")
                  << " qB_depth=" << broker.queueDepth("qB")
                  << " loop_drops=" << broker.dlxLoopDropsCount() << "\n";
    }

    std::cout << "PASS: Scenario 3 verified x-death history accumulation and DLX loop guard.\n";
    return 0;
}

int runAllScenarios()
{
    if (runDeliveryLimitPoisonIsolationScenario() != 0) {
        return 1;
    }
    if (runNackRejectAndTtlDlxScenario() != 0) {
        return 1;
    }
    if (runXDeathHistoryAndDlxLoopGuardScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 034 SCENARIOS PASSED\n";
    return 0;
}
