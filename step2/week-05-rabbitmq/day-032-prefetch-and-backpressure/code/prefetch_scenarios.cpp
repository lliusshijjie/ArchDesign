#include "prefetch_scenarios.hpp"
#include "prefetch_broker.hpp"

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

struct SimSummary {
    int ticks = 0;
    ConsumerSnapshot slow;
    ConsumerSnapshot fast;
};

// 模拟 20 条消息，fast 每 1 tick 处理完 1 条，slow 每 10 ticks 处理完 1 条。
SimSummary runTickSimulation(size_t prefetch_count)
{
    PrefetchBroker broker;
    broker.setChannelQos("ch-fast", prefetch_count, PrefetchScope::kPerConsumer);
    broker.setChannelQos("ch-slow", prefetch_count, PrefetchScope::kPerConsumer);
    broker.registerConsumer("fast", "ch-fast");
    broker.registerConsumer("slow", "ch-slow");

    for (int i = 1; i <= 20; ++i) {
        broker.enqueue("msg-" + std::to_string(i));
    }
    broker.dispatchAvailable();

    int ticks = 0;
    int fast_busy = 0;
    int slow_busy = 0;

    while (broker.totalAcked() < 20) {
        ++ticks;
        if (broker.consumerStats("fast").current_unacked > 0) {
            ++fast_busy;
            if (fast_busy >= 1) {
                std::string id;
                broker.ackOldest("fast", id);
                fast_busy = 0;
            }
        }
        if (broker.consumerStats("slow").current_unacked > 0) {
            ++slow_busy;
            if (slow_busy >= 10) {
                std::string id;
                broker.ackOldest("slow", id);
                slow_busy = 0;
            }
        }
        broker.dispatchAvailable();
    }

    return SimSummary{
        ticks,
        broker.consumerStats("slow"),
        broker.consumerStats("fast")
    };
}

}  // namespace

int runPrefetch0Vs1VsNScenario()
{
    std::cout << "=== Scenario 1: prefetch_0_vs_1_vs_n ===\n";

    // prefetch=0（无界）：轮询瞬间把 10 条塞给 slow、10 条塞给 fast，slow 积压 10 条、拖慢整批到 100 ticks！
    const SimSummary p0 = runTickSimulation(0);
    require(p0.slow.peak_unacked == 10 && p0.slow.total_acked == 10 &&
                p0.fast.total_acked == 10 && p0.ticks == 100,
            "prefetch=0 dumps half of queue onto slow consumer");

    // prefetch=1：slow 最多持有 1 条，fast 抢走其余 19 条或 18 条，总耗时暴降。
    const SimSummary p1 = runTickSimulation(1);
    require(p1.slow.peak_unacked == 1 && p1.fast.peak_unacked == 1 &&
                p1.fast.total_acked >= 17 && p1.ticks <= 25,
            "prefetch=1 caps slow unacked=1 and lets fast drain almost all messages");

    // prefetch=3：slow 最多持有 3 条，既给 fast 留了流水线空间又把 slow 内存上限锁死在 3。
    const SimSummary p3 = runTickSimulation(3);
    require(p3.slow.peak_unacked == 3 && p3.fast.peak_unacked == 3 &&
                p3.fast.total_acked >= 14 && p3.ticks < p0.ticks,
            "prefetch=3 caps slow unacked=3 with pipelined fast delivery");

    std::cout << "[prefetch=0] ticks=" << p0.ticks << " slow_peak=" << p0.slow.peak_unacked
              << " slow_acked=" << p0.slow.total_acked << " fast_acked=" << p0.fast.total_acked << "\n";
    std::cout << "[prefetch=1] ticks=" << p1.ticks << " slow_peak=" << p1.slow.peak_unacked
              << " slow_acked=" << p1.slow.total_acked << " fast_acked=" << p1.fast.total_acked << "\n";
    std::cout << "[prefetch=3] ticks=" << p3.ticks << " slow_peak=" << p3.slow.peak_unacked
              << " slow_acked=" << p3.slow.total_acked << " fast_acked=" << p3.fast.total_acked << "\n";
    std::cout << "PASS: Scenario 1 verified prefetch=0 vs 1 vs 3 distribution and in-flight caps.\n";
    return 0;
}

int runSlowVsFastDispatchScenario()
{
    std::cout << "=== Scenario 2: slow_vs_fast_dispatch ===\n";

    PrefetchBroker broker;
    broker.setChannelQos("ch-1", 2, PrefetchScope::kPerConsumer);
    broker.setChannelQos("ch-2", 2, PrefetchScope::kPerConsumer);
    broker.registerConsumer("slow", "ch-1");
    broker.registerConsumer("fast", "ch-2");

    for (int i = 1; i <= 10; ++i) {
        broker.enqueue("m" + std::to_string(i));
    }

    // 初始最多只能派出 4 条（每消费者 2 条），其余 6 条留在队列受背压保护。
    const size_t first_wave = broker.dispatchAvailable();
    require(first_wave == 4 && broker.readyDepth() == 6,
            "initial dispatch bounded to 2 + 2, 6 remain in ready queue");

    // 只有 fast 连续 ACK 2 条时，释放的配额会立刻把后续消息派给 fast，而不触碰满额的 slow。
    std::string id;
    require(broker.ackOldest("fast", id), "fast ack 1");
    require(broker.ackOldest("fast", id), "fast ack 2");
    const size_t second_wave = broker.dispatchAvailable();
    require(second_wave == 2 && broker.consumerStats("slow").current_unacked == 2 &&
                broker.consumerStats("fast").current_unacked == 2 && broker.readyDepth() == 4,
            "new deliveries route only to fast consumer while slow stays capped at prefetch=2");

    std::cout << "[backpressure] wave1=" << first_wave << " ready_left=6 -> fast_ack_x2 -> wave2="
              << second_wave << " ready_left=" << broker.readyDepth() << "\n";
    std::cout << "PASS: Scenario 2 verified ready-queue backpressure when slow consumer hits prefetch cap.\n";
    return 0;
}

int runPerConsumerVsChannelGlobalScenario()
{
    std::cout << "=== Scenario 3: per_consumer_vs_channel_global ===\n";

    // A. global=false（kPerConsumer）：同通道 2 个消费者各享 prefetch=4，通道累计在途可达 8 条。
    {
        PrefetchBroker broker;
        broker.setChannelQos("shared-ch", 4, PrefetchScope::kPerConsumer);
        broker.registerConsumer("c1", "shared-ch");
        broker.registerConsumer("c2", "shared-ch");
        for (int i = 1; i <= 12; ++i) {
            broker.enqueue("x" + std::to_string(i));
        }
        const size_t sent = broker.dispatchAvailable();
        require(sent == 8 && broker.channelUnacked("shared-ch") == 8 && broker.readyDepth() == 4,
                "kPerConsumer allows 4 + 4 = 8 in-flight on shared channel");
        std::cout << "[global=false] prefetch=4 consumers=2 -> channel_unacked="
                  << broker.channelUnacked("shared-ch") << "\n";
    }

    // B. global=true（kPerChannelGlobal）：同通道 2 个消费者共享 prefetch=4，整条通道最多 4 条在途。
    {
        PrefetchBroker broker;
        broker.setChannelQos("shared-ch", 4, PrefetchScope::kPerChannelGlobal);
        broker.registerConsumer("c1", "shared-ch");
        broker.registerConsumer("c2", "shared-ch");
        for (int i = 1; i <= 12; ++i) {
            broker.enqueue("x" + std::to_string(i));
        }
        const size_t sent = broker.dispatchAvailable();
        require(sent == 4 && broker.channelUnacked("shared-ch") == 4 && broker.readyDepth() == 8,
                "kPerChannelGlobal caps total unacked across c1+c2 at 4");

        // c1 释放 1 条，通道空出 1 个名额，再派发 1 条。
        std::string acked;
        require(broker.ackOldest("c1", acked), "c1 acks one");
        require(broker.dispatchAvailable() == 1 && broker.channelUnacked("shared-ch") == 4,
                "channel quota refills by 1 after c1 ACK");
        std::cout << "[global=true] prefetch=4 consumers=2 -> channel_unacked="
                  << broker.channelUnacked("shared-ch") << " ready_left=" << broker.readyDepth() << "\n";
    }

    std::cout << "PASS: Scenario 3 verified global=false (per-consumer) vs global=true (per-channel).\n";
    return 0;
}

int runAllScenarios()
{
    if (runPrefetch0Vs1VsNScenario() != 0) {
        return 1;
    }
    if (runSlowVsFastDispatchScenario() != 0) {
        return 1;
    }
    if (runPerConsumerVsChannelGlobalScenario() != 0) {
        return 1;
    }
    std::cout << "ALL DAY 032 SCENARIOS PASSED\n";
    return 0;
}
