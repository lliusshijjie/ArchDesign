#include "ack_scenarios.hpp"
#include "ack_broker.hpp"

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

int runAutoVsManualAckScenario()
{
    std::cout << "=== Scenario 1: auto_vs_manual_ack ===\n";

    // 1. auto_ack=true：投递即移除；消费者中途崩溃 -> 消息永久丢失。
    {
        AckQueueBroker b;
        b.enqueue("pay-1", "acct-A", 50);
        Delivery d;
        require(b.deliver("c1", /*auto_ack=*/true, d), "deliver auto_ack");
        require(b.readyCount() == 0 && b.totalUnackedCount() == 0, "auto_ack removes immediately");
        // c1 在处理业务前崩溃并断连。
        const size_t requeued = b.disconnectConsumer("c1");
        Delivery d2;
        require(requeued == 0 && !b.deliver("c2", true, d2),
                "auto_ack crash loses message permanently (at-most-once)");
    }

    // 2. auto_ack=false：未 ACK 前崩溃断连 -> 自动重投给 c2，且 redelivered=true。
    {
        AckQueueBroker b;
        b.enqueue("pay-1", "acct-A", 50);
        Delivery d;
        require(b.deliver("c1", /*auto_ack=*/false, d), "deliver manual ack");
        require(!d.item.redelivered && d.item.delivery_count == 1 && b.unackedCount("c1") == 1,
                "first delivery held in unacked");

        const size_t requeued = b.disconnectConsumer("c1");
        require(requeued == 1 && b.readyCount() == 1, "disconnect requeues unacked item");

        Delivery d2;
        require(b.deliver("c2", /*auto_ack=*/false, d2), "c2 receives redelivered item");
        require(d2.item.redelivered && d2.item.delivery_count == 2,
                "redelivered flag and delivery_count incremented");
        require(b.ack("c2", d2.delivery_tag), "c2 ACKs");
        require(b.readyCount() == 0 && b.totalUnackedCount() == 0 && b.ackedCount() == 1,
                "cleanly settled");
    }

    std::cout << "[auto_ack vs manual_ack] auto_ack_lost=1 manual_redelivered=1 acked=1\n";
    std::cout << "PASS: Scenario 1 verified at-most-once loss vs manual-ACK redelivery.\n";
    return 0;
}

int runCrashAfterWriteBeforeAckScenario()
{
    std::cout << "=== Scenario 2: crash_after_write_before_ack ===\n";

    auto runCase = [](bool idempotency_enabled) -> AccountLedger {
        AckQueueBroker b;
        AccountLedger ledger(idempotency_enabled);
        b.enqueue("tx-100", "alice", 100);

        // c1 收到消息后把 +100 写入业务库，但还没来得及发 basic.ack 就进程崩溃。
        Delivery d1;
        require(b.deliver("c1", false, d1), "c1 delivers");
        ledger.applyCredit(d1.item.msg_id, d1.item.account, d1.item.amount);
        b.disconnectConsumer("c1");

        // c2 收到重投（redelivered=true），同样执行业务逻辑并发送 basic.ack。
        Delivery d2;
        require(b.deliver("c2", false, d2) && d2.item.redelivered, "c2 gets redelivery");
        ledger.applyCredit(d2.item.msg_id, d2.item.account, d2.item.amount);
        require(b.ack("c2", d2.delivery_tag), "c2 ACKs");
        return ledger;
    };

    const AccountLedger unsafe = runCase(false);
    require(unsafe.balance("alice") == 200 && unsafe.appliedWrites() == 2,
            "without idempotency, crash-before-ack double-credits alice to 200");

    const AccountLedger safe = runCase(true);
    require(safe.balance("alice") == 100 && safe.appliedWrites() == 1 &&
                safe.deduplicatedSkips() == 1,
            "with idempotency, redelivery is deduplicated and balance stays exact 100");

    std::cout << "[no-idempotency] alice=" << unsafe.balance("alice")
              << " writes=" << unsafe.appliedWrites() << "\n";
    std::cout << "[with-idempotency] alice=" << safe.balance("alice")
              << " writes=" << safe.appliedWrites()
              << " dedup_skips=" << safe.deduplicatedSkips() << "\n";
    std::cout << "PASS: Scenario 2 verified crash-after-write-before-ack requires consumer idempotency.\n";
    return 0;
}

int runNackRequeueVsDiscardScenario()
{
    std::cout << "=== Scenario 3: nack_requeue_vs_discard ===\n";

    AckQueueBroker b;
    b.enqueue("job-1", "bob", 10);
    b.enqueue("job-2", "bob", 20);

    // 1. job-1 执行 nack(requeue=true) -> 重回就绪队列且 redelivered=true。
    Delivery d1;
    require(b.deliver("c1", false, d1) && d1.item.msg_id == "job-1", "deliver job-1");
    require(b.nack("c1", d1.delivery_tag, /*requeue=*/true), "nack requeue=true");
    require(b.readyCount() == 2 && b.unackedCount("c1") == 0, "job-1 back in ready queue");

    Delivery d1_retry;
    require(b.deliver("c2", false, d1_retry) && d1_retry.item.msg_id == "job-1" &&
                d1_retry.item.redelivered && d1_retry.item.delivery_count == 2,
            "c2 gets requeued job-1 with delivery_count=2");
    require(b.ack("c2", d1_retry.delivery_tag), "ack retried job-1");

    // 2. job-2 执行 nack(requeue=false) -> 直接移出队列进入 discard/DLX。
    Delivery d2;
    require(b.deliver("c1", false, d2) && d2.item.msg_id == "job-2", "deliver job-2");
    require(b.nack("c1", d2.delivery_tag, /*requeue=*/false), "nack requeue=false");
    require(b.readyCount() == 0 && b.totalUnackedCount() == 0 && b.discardedCount() == 1,
            "job-2 discarded rather than requeued");

    std::cout << "[nack] requeued_then_acked=" << b.ackedCount()
              << " discarded=" << b.discardedCount() << "\n";
    std::cout << "PASS: Scenario 3 verified nack(requeue=true) vs nack(requeue=false).\n";
    return 0;
}

int runAllScenarios()
{
    if (runAutoVsManualAckScenario() != 0) {
        return 1;
    }
    if (runCrashAfterWriteBeforeAckScenario() != 0) {
        return 1;
    }
    if (runNackRequeueVsDiscardScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 031 SCENARIOS PASSED\n";
    return 0;
}
