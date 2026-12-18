#include "routing_scenarios.hpp"
#include "exchange_router.hpp"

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

int runDirectVsTopicScenario()
{
    std::cout << "=== Scenario 1: direct_vs_topic_matching ===\n";

    BrokerRouter router;
    router.declareExchange("orders.direct", ExchangeType::kDirect);
    router.declareExchange("orders.topic", ExchangeType::kTopic);

    router.declareQueue("q.direct_exact");
    router.declareQueue("q.eu_created");
    router.declareQueue("q.all_orders");
    router.declareQueue("q.failures");

    require(router.bindQueue("orders.direct", "q.direct_exact", "order.eu.created"), "bind direct");
    require(router.bindQueue("orders.topic", "q.eu_created", "order.*.created"), "bind topic *");
    require(router.bindQueue("orders.topic", "q.all_orders", "order.#"), "bind topic #");
    require(router.bindQueue("orders.topic", "q.failures", "#.failed"), "bind topic #.failed");

    // 1. direct 只按全字面量匹配，通配符模式在 direct 上也是字面量。
    const auto d_hit = router.publish("orders.direct", "order.eu.created", "d1");
    const auto d_miss = router.publish("orders.direct", "order.us.created", "d2");
    require(d_hit.matched_queues == std::vector<std::string>({"q.direct_exact"}), "direct exact hit");
    require(d_miss.dropped_silently && d_miss.matched_queues.empty(), "direct misses order.us.created");

    // 2. topic 精确分流。
    const auto t1 = router.publish("orders.topic", "order.eu.created", "m1");
    const auto t2 = router.publish("orders.topic", "order.us.v2.created", "m2");
    const auto t3 = router.publish("orders.topic", "payment.us.failed", "m3");
    require(t1.matched_queues == std::vector<std::string>({"q.eu_created", "q.all_orders"}),
            "order.eu.created hits both * and #");
    require(t2.matched_queues == std::vector<std::string>({"q.all_orders"}),
            "order.us.v2.created does NOT match single-word '*'");
    require(t3.matched_queues == std::vector<std::string>({"q.failures"}),
            "payment.us.failed matches #.failed");

    std::cout << "[direct] hit=" << d_hit.matched_queues.size()
              << " miss_dropped=" << (d_miss.dropped_silently ? 1 : 0) << "\n";
    std::cout << "[topic] q.eu_created=" << router.queueDepth("q.eu_created")
              << " q.all_orders=" << router.queueDepth("q.all_orders")
              << " q.failures=" << router.queueDepth("q.failures") << "\n";
    std::cout << "PASS: Scenario 1 verified direct exact match vs topic wildcard routing.\n";
    return 0;
}

int runDedupAndWildcardsScenario()
{
    std::cout << "=== Scenario 2: dedup_and_topic_wildcards ===\n";

    // 1. 验证 topic 边界：* 必须恰好 1 个词，# 可以匹配 0 个或多个词。
    require(matchTopicPattern("#", ""), "# matches empty key");
    require(matchTopicPattern("order.#", "order"), "order.# matches 0 trailing words");
    require(!matchTopicPattern("*", ""), "* does not match empty key");
    require(!matchTopicPattern("order.*", "order"), "order.* requires 1 word");
    require(!matchTopicPattern("order.*", "order.a.b"), "order.* rejects 2 words");
    require(matchTopicPattern("a.#.b.#.c", "a.x.y.b.c"), "multi-# matches");

    // 2. 两条重叠绑定同时指向同一个队列时，RabbitMQ 只向该队列投递一次（去重）。
    BrokerRouter router;
    router.declareExchange("events", ExchangeType::kTopic);
    router.declareQueue("q.audit");
    router.bindQueue("events", "q.audit", "order.#");
    router.bindQueue("events", "q.audit", "*.eu.*");

    const auto rep = router.publish("events", "order.eu.paid", "evt-99");
    require(rep.matched_queues == std::vector<std::string>({"q.audit"}),
            "overlapping bindings deduplicate destination queue");
    require(router.queueDepth("q.audit") == 1, "exactly 1 message enqueued despite 2 matching bindings");

    std::cout << "[dedup] matching_bindings=2 enqueued_copies=" << router.queueDepth("q.audit") << "\n";
    std::cout << "PASS: Scenario 2 verified topic edge cases and per-publish queue deduplication.\n";
    return 0;
}

int runUnroutableFallbackScenario()
{
    std::cout << "=== Scenario 3: unroutable_mandatory_and_ae ===\n";

    BrokerRouter router;
    router.declareExchange("main.ex", ExchangeType::kDirect);
    router.declareExchange("guarded.ex", ExchangeType::kDirect, "ae.ex");
    router.declareExchange("ae.ex", ExchangeType::kFanout);

    router.declareQueue("q.main");
    router.declareQueue("q.unrouted");
    router.bindQueue("main.ex", "q.main", "ok");
    router.bindQueue("guarded.ex", "q.main", "ok");
    router.bindQueue("ae.ex", "q.unrouted", "");

    // 1. mandatory=false 且无 AE -> 静默丢弃（黑洞）。
    const auto r_drop = router.publish("main.ex", "typo.key", "lost", /*mandatory=*/false);
    require(r_drop.dropped_silently && !r_drop.returned_to_publisher, "silent drop when mandatory=false");

    // 2. mandatory=true 且无 AE -> basic.return 退回发布者。
    const auto r_ret = router.publish("main.ex", "typo.key", "refund-me", /*mandatory=*/true);
    require(r_ret.returned_to_publisher && router.returnedMessages().size() == 1 &&
                router.returnedMessages()[0].payload == "refund-me",
            "mandatory=true emits basic.return");

    // 3. 配有 Alternate Exchange 且 even mandatory=true -> 由 AE 兜底入 q.unrouted，视为已路由，不再 basic.return。
    const auto r_ae = router.publish("guarded.ex", "typo.key", "captured", /*mandatory=*/true);
    require(r_ae.routed_via_ae && !r_ae.returned_to_publisher &&
                router.queueDepth("q.unrouted") == 1,
            "AE captures unroutable message and suppresses basic.return");

    std::cout << "[fallback] silent_drop=" << (r_drop.dropped_silently ? 1 : 0)
              << " mandatory_returned=" << router.returnedMessages().size()
              << " ae_captured=" << router.queueDepth("q.unrouted") << "\n";
    std::cout << "PASS: Scenario 3 verified silent drop vs basic.return vs Alternate Exchange.\n";
    return 0;
}

int runAllScenarios()
{
    if (runDirectVsTopicScenario() != 0) {
        return 1;
    }
    if (runDedupAndWildcardsScenario() != 0) {
        return 1;
    }
    if (runUnroutableFallbackScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 029 SCENARIOS PASSED\n";
    return 0;
}
