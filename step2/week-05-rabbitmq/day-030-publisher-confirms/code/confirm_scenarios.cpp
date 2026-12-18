#include "confirm_scenarios.hpp"
#include "confirm_channel.hpp"

#include <algorithm>
#include <iostream>
#include <set>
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

int runConfirmOrderingScenario()
{
    std::cout << "=== Scenario 1: confirm_ordering ===\n";

    ConfirmChannelSession session;
    session.addRoutableKey("orders.created");
    session.confirmSelect();

    // 发布 5 条暂缓确认的消息，检查单调 seq_no 1..5。
    for (int i = 1; i <= 5; ++i) {
        const uint64_t seq = session.publish(
            PublishItem{"m" + std::to_string(i), "orders.created", "body", true},
            BrokerAction::kPersistHoldAck);
        require(seq == static_cast<uint64_t>(i), "seq_no increments monotonically from 1");
    }
    require(session.outstandingCount() == 5, "5 unconfirmed messages outstanding");

    // 批量 ack(seq=3, multiple=true) 一次性结清 1..3，然后 nack(4) 并单条 ack(5)。
    session.brokerAck(3, /*multiple=*/true);
    require(session.outstandingCount() == 2, "seq 1..3 settled by cumulative ack");

    session.brokerNack(4, /*multiple=*/false);
    require(session.outstandingCount() == 1 && session.nackedItems().size() == 1 &&
                session.nackedItems()[0].msg_id == "m4",
            "nack(4) moves m4 out of outstanding for retry");

    session.brokerAck(5, /*multiple=*/false);
    require(session.outstandingCount() == 0, "all initial seqs settled");

    // 重发被 nack 的 m4，拿到 seq=6 并立刻确认。
    const uint64_t retry_seq = session.publish(session.nackedItems()[0], BrokerAction::kPersistAndAckNow);
    require(retry_seq == 6 && session.outstandingCount() == 0, "retried m4 confirmed at seq=6");

    std::cout << "[confirm ordering] settled 1..3 (multiple), nacked 4 -> retried seq=6, acked 5; outstanding=0\n";
    std::cout << "PASS: Scenario 1 verified monotonic seq_no, cumulative ack, and nack retry.\n";
    return 0;
}

int runMandatoryReturnBeforeAckScenario()
{
    std::cout << "=== Scenario 2: mandatory_return_before_ack ===\n";

    ConfirmChannelSession session;
    session.addRoutableKey("orders.created");
    session.confirmSelect();

    const uint64_t seq = session.publish(
        PublishItem{"unrouted-1", "no.such.binding", "payload", /*mandatory=*/true},
        BrokerAction::kPersistAndAckNow);
    require(seq == 1 && session.outstandingCount() == 0, "unroutable mandatory message still gets acked");
    require(session.returnedItems().size() == 1 && session.returnedItems()[0].msg_id == "unrouted-1",
            "basic.return received by publisher");
    require(session.brokerPersistedLog().empty(), "unroutable message was not persisted to any queue");

    // 核对事件顺序：BASIC_RETURN 必须严格早于同一 seq_no 的 BASIC_ACK。
    uint64_t return_step = 0;
    uint64_t ack_step = 0;
    for (const auto& ev : session.eventLog()) {
        if (ev.seq_no == seq && ev.kind == ConfirmEventKind::kReturn) {
            return_step = ev.step;
        }
        if (ev.seq_no == seq && ev.kind == ConfirmEventKind::kAck) {
            ack_step = ev.step;
        }
    }
    require(return_step > 0 && ack_step > return_step,
            "RabbitMQ guarantees basic.return arrives strictly before basic.ack");

    std::cout << "[order] return_step=" << return_step << " < ack_step=" << ack_step
              << " persisted=" << session.brokerPersistedLog().size() << "\n";
    std::cout << "PASS: Scenario 2 verified basic.return precedes basic.ack for unroutable mandatory publish.\n";
    return 0;
}

int runDisconnectIndoubtResendScenario()
{
    std::cout << "=== Scenario 3: disconnect_indoubt_resend ===\n";

    ConfirmChannelSession session;
    session.addRoutableKey("orders.created");
    session.confirmSelect();

    // m1：已落盘并拿到 confirm；
    // m2：Broker 已落盘，但 confirm 还没发回给客户端连接就断了（典型未知态）；
    // m3：在网络半途中丢失，Broker 根本没收到。
    session.publish(PublishItem{"m1", "orders.created", "1", true}, BrokerAction::kPersistAndAckNow);
    session.publish(PublishItem{"m2", "orders.created", "2", true}, BrokerAction::kPersistHoldAck);
    session.publish(PublishItem{"m3", "orders.created", "3", true}, BrokerAction::kDropBeforePersist);

    require(session.outstandingCount() == 2, "m2 and m3 are unconfirmed before disconnect");
    const auto in_doubt = session.simulateDisconnect();
    require(in_doubt.size() == 2 && in_doubt[0].msg_id == "m2" && in_doubt[1].msg_id == "m3",
            "disconnect isolates m2 and m3 as in-doubt");

    // 重连并重新开启 confirmSelect：seq_no 从 1 重新计数，重发所有未知态消息。
    session.reconnectAndSelect();
    for (const auto& item : in_doubt) {
        session.publish(item, BrokerAction::kPersistAndAckNow);
    }
    require(session.nextSeqNo() == 3 && session.outstandingCount() == 0,
            "seq_no restarted at 1 on new channel and all in-doubt items confirmed");

    // 核对 Broker 落盘日志：m1, m2, m2(重复), m3 —— 零丢失但必然出现 m2 重复，印证消费端必须幂等。
    const auto& persisted = session.brokerPersistedLog();
    const std::set<std::string> unique_ids(persisted.begin(), persisted.end());
    require(unique_ids == std::set<std::string>({"m1", "m2", "m3"}), "zero message loss");
    require(std::count(persisted.begin(), persisted.end(), "m2") == 2,
            "replaying in-doubt m2 produces at-least-once duplicate on broker");

    std::cout << "[indoubt replay] persisted_total=" << persisted.size()
              << " unique=" << unique_ids.size()
              << " m2_copies=" << std::count(persisted.begin(), persisted.end(), "m2") << "\n";
    std::cout << "PASS: Scenario 3 verified zero loss and duplicate risk on disconnect-before-confirm.\n";
    return 0;
}

int runAllScenarios()
{
    if (runConfirmOrderingScenario() != 0) {
        return 1;
    }
    if (runMandatoryReturnBeforeAckScenario() != 0) {
        return 1;
    }
    if (runDisconnectIndoubtResendScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 030 SCENARIOS PASSED\n";
    return 0;
}
