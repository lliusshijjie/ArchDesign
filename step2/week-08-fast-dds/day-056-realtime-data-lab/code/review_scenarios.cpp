#include "review_scenarios.hpp"

#include "realtime_channel.hpp"

#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

DiscoveryRecord makePub(const RealtimeQos& qos)
{
    return DiscoveryRecord{0, "pub1", "pointcloud", "PointCloud2", qos};
}

DiscoveryRecord makeSub(const std::string& id, const RealtimeQos& qos)
{
    return DiscoveryRecord{0, id, "pointcloud", "PointCloud2", qos};
}

}  // namespace

int runZeroCopyFlowScenario()
{
    const RealtimeQos qos{LabReliability::Reliable, LabDurability::Volatile, 100, 400};
    RealtimeDataChannel ch(4, 100, 400);

    // Subscriber starts BEFORE publisher (reverse start order).
    ch.registerSubscriber(makeSub("sub_a", qos));
    ch.registerSubscriber(makeSub("sub_b", qos));
    ch.registerPublisher(makePub(qos));

    require(ch.isSubscriberMatched("sub_a") && ch.isSubscriberMatched("sub_b"),
            "both subscribers must match symmetrically");

    for (int64_t seq = 1; seq <= 6; ++seq) {
        const RealtimeFrame* w_ptr = ch.publishFrame(seq, seq * 20, "frame_" + std::to_string(seq));
        require(w_ptr != nullptr, "publish failed unexpectedly");

        auto ha = ch.takeLoan("sub_a");
        auto hb = ch.takeLoan("sub_b");
        require(ha.has_value() && hb.has_value(), "both subscribers must receive frame");
        require(ha->ptr == w_ptr && hb->ptr == w_ptr, "zero-copy pointer identity mismatch");
        require(ha->ptr->seq == seq, "payload seq mismatch");

        ch.returnLoan(*ha);
        ch.returnLoan(*hb);
    }

    const auto m = ch.metrics();
    require(m.frames_published == 6 && m.payload_copies == 0 && ch.freeSlots() == 4,
            "expected 6 zero-copy frames and all slots returned free");

    std::cout << "[day056 zero-copy-flow] frames=" << m.frames_published
              << " copies=0 free_slots=" << ch.freeSlots() << "\n";
    return 0;
}

int runQosMismatchIsolationScenario()
{
    const RealtimeQos pub_qos{LabReliability::Reliable, LabDurability::Volatile, 100, 400};
    const RealtimeQos ok_sub_qos{LabReliability::Reliable, LabDurability::Volatile, 100, 400};
    const RealtimeQos bad_sub_qos{LabReliability::Reliable, LabDurability::TransientLocal, 100, 400};

    RealtimeDataChannel ch(4, 100, 400);
    ch.registerPublisher(makePub(pub_qos));
    require(ch.registerSubscriber(makeSub("sub_ok", ok_sub_qos)), "compatible sub must match");
    require(!ch.registerSubscriber(makeSub("sub_bad", bad_sub_qos)), "incompatible sub must be rejected");

    require(ch.publishFrame(1, 10, "ok_data") != nullptr, "publish should succeed");
    require(ch.takeLoan("sub_bad") == std::nullopt, "rejected sub must receive 0 frames");

    auto h_ok = ch.takeLoan("sub_ok");
    require(h_ok.has_value() && h_ok->ptr->payload == "ok_data", "compatible sub must receive frame");
    ch.returnLoan(*h_ok);

    const auto m = ch.metrics();
    require(m.matched_subscribers == 1 && m.qos_rejections == 1, "expected 1 match and 1 rejection");

    std::cout << "[day056 qos-isolation] matched=" << m.matched_subscribers
              << " rejected=" << m.qos_rejections << "\n";
    return 0;
}

int runSlowReaderLoanBackpressureScenario()
{
    const RealtimeQos qos{LabReliability::Reliable, LabDurability::Volatile, 100, 400};
    RealtimeDataChannel ch(3, 100, 400);
    ch.registerPublisher(makePub(qos));
    ch.registerSubscriber(makeSub("fast", qos));
    ch.registerSubscriber(makeSub("slow", qos));

    std::vector<LabLoanHandle> slow_held;
    for (int64_t seq = 1; seq <= 3; ++seq) {
        require(ch.publishFrame(seq, seq * 10, "p" + std::to_string(seq)) != nullptr,
                "first 3 frames must fit pool");
        auto hf = ch.takeLoan("fast");
        auto hs = ch.takeLoan("slow");
        require(hf.has_value() && hs.has_value(), "both readers must take frame");
        ch.returnLoan(*hf);  // fast returns immediately
        slow_held.push_back(*hs);  // slow pins slot
    }

    // 4th frame must fail cleanly because slow reader pins all 3 slots.
    require(ch.publishFrame(4, 40, "blocked") == nullptr, "4th loan must fail when pool full");
    require(ch.metrics().loan_exhaustions == 1, "expected 1 exhaustion event");
    require(slow_held[0].ptr->seq == 1 && slow_held[2].ptr->seq == 3,
            "pinned slow-reader slots must stay intact");

    // Slow reader releases slots -> publishing resumes cleanly.
    for (const auto& h : slow_held) {
        ch.returnLoan(h);
    }
    const RealtimeFrame* resumed = ch.publishFrame(4, 50, "resumed");
    require(resumed != nullptr && resumed->payload == "resumed", "publish must resume after return");
    auto hf = ch.takeLoan("fast");
    auto hs = ch.takeLoan("slow");
    require(hf.has_value() && hs.has_value(), "resumed frame must reach both readers");
    ch.returnLoan(*hf);
    ch.returnLoan(*hs);

    std::cout << "[day056 slow-reader-backpressure] exhaustions=1 resumed=1 free_slots="
              << ch.freeSlots() << "\n";
    return 0;
}

int runPublisherCrashScenario()
{
    const RealtimeQos qos{LabReliability::Reliable, LabDurability::Volatile, 100, 400};
    RealtimeDataChannel ch(4, 100, 400);
    ch.registerPublisher(makePub(qos));
    ch.registerSubscriber(makeSub("sub1", qos));

    // Normal publish at t=0.
    require(ch.publishFrame(1, 0, "alive") != nullptr, "initial publish failed");
    auto h1 = ch.takeLoan("sub1");
    ch.returnLoan(*h1);

    // Pause data publishing while keeping heartbeats alive -> only deadline misses.
    ch.sendHeartbeat(150);
    ch.advanceTime(150);
    auto m_pause = ch.metrics();
    require(m_pause.deadline_missed == 1 && m_pause.liveliness_alive == 1 && m_pause.liveliness_not_alive == 0,
            "pause with heartbeat must trigger deadline miss only");
    require(ch.isSubscriberMatched("sub1"), "matched endpoint must stay matched while alive");

    // Publisher crashes (no samples, no heartbeats) -> liveliness expires at 150 + 400 = 550.
    ch.advanceTime(550);
    auto m_crash = ch.metrics();
    require(m_crash.liveliness_alive == 0 && m_crash.liveliness_not_alive == 1,
            "crash must expire liveliness");
    require(!ch.isSubscriberMatched("sub1"), "expired publisher must unmatch subscriber");

    std::cout << "[day056 publisher-crash] pause_missed=" << m_pause.deadline_missed
              << " crash_alive=" << m_crash.liveliness_alive
              << " crash_not_alive=" << m_crash.liveliness_not_alive << "\n";
    return 0;
}

int runAllScenarios()
{
    if (runZeroCopyFlowScenario() != 0) return 1;
    if (runQosMismatchIsolationScenario() != 0) return 1;
    if (runSlowReaderLoanBackpressureScenario() != 0) return 1;
    if (runPublisherCrashScenario() != 0) return 1;
    return 0;
}
