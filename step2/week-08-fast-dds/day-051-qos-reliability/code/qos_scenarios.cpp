#include "qos_scenarios.hpp"

#include "qos_matcher.hpp"
#include "rtps_channel.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

}  // namespace

int runRxoQosCompatibilityScenario()
{
    const EndpointQos reliable_vol{ReliabilityKind::Reliable, DurabilityKind::Volatile, 50};
    const EndpointQos best_effort_vol{ReliabilityKind::BestEffort, DurabilityKind::Volatile, 100};
    const EndpointQos reliable_tl{ReliabilityKind::Reliable, DurabilityKind::TransientLocal, 50};
    const EndpointQos slow_deadline{ReliabilityKind::Reliable, DurabilityKind::Volatile, 100};

    require(QosMatcher::checkRxo(reliable_vol, best_effort_vol).compatible,
            "Reliable offered must satisfy BestEffort requested");

    const auto rel_fail = QosMatcher::checkRxo(best_effort_vol, reliable_vol);
    require(!rel_fail.compatible && rel_fail.incompatible_policies.size() == 2,
            "BestEffort/deadline=100 offered must fail Reliability and Deadline");
    require(rel_fail.incompatible_policies[0] == QosPolicyId::Reliability,
            "expected Reliability incompatibility");

    const auto dur_fail = QosMatcher::checkRxo(reliable_vol, reliable_tl);
    require(!dur_fail.compatible && dur_fail.incompatible_policies.size() == 1 &&
                dur_fail.incompatible_policies[0] == QosPolicyId::Durability,
            "Volatile offered must fail TransientLocal requested");

    const auto dl_fail = QosMatcher::checkRxo(slow_deadline, reliable_vol);
    require(!dl_fail.compatible && dl_fail.incompatible_policies.size() == 1 &&
                dl_fail.incompatible_policies[0] == QosPolicyId::Deadline,
            "offered deadline 100 must fail requested deadline 50");

    std::cout << "[day051 rxo-compat] matrix_checks=4 passed=1\n";
    return 0;
}

int runBestEffortVsReliableLossScenario()
{
    const EndpointQos be{ReliabilityKind::BestEffort, DurabilityKind::Volatile, 100};
    const EndpointQos rel{ReliabilityKind::Reliable, DurabilityKind::Volatile, 100};

    RtpsChannel be_ch(be, be);
    be_ch.setDroppedSequences({2, 4});
    for (int i = 1; i <= 6; ++i) {
        be_ch.publish("s" + std::to_string(i));
    }
    be_ch.runHeartbeatAckNackRepair();
    require(be_ch.delivered().size() == 4, "BestEffort must deliver only 4/6 samples on loss");
    require(be_ch.retransmissionCount() == 0, "BestEffort must not retransmit");

    RtpsChannel rel_ch(rel, rel);
    rel_ch.setDroppedSequences({2, 4});
    for (int i = 1; i <= 6; ++i) {
        rel_ch.publish("s" + std::to_string(i));
    }
    // Before repair, only seq 1 can be delivered in order; 3,5,6 sit in reorder buffer.
    require(rel_ch.delivered().size() == 1, "Reliable must hold out-of-order samples until gap repaired");
    const std::size_t repaired = rel_ch.runHeartbeatAckNackRepair();
    require(repaired == 2 && rel_ch.retransmissionCount() == 2, "expected 2 retransmissions");
    require(rel_ch.delivered().size() == 6, "Reliable must deliver all 6 samples after repair");
    for (int i = 0; i < 6; ++i) {
        require(rel_ch.delivered()[static_cast<std::size_t>(i)].seq == i + 1,
                "Reliable delivery must be strictly in order");
    }

    std::cout << "[day051 loss-compare] best_effort=" << be_ch.delivered().size()
              << "/6 reliable=" << rel_ch.delivered().size()
              << "/6 retransmits=" << rel_ch.retransmissionCount() << "\n";
    return 0;
}

int runTransientLocalLateJoinerScenario()
{
    const EndpointQos w_vol{ReliabilityKind::Reliable, DurabilityKind::Volatile, 100};
    const EndpointQos r_vol{ReliabilityKind::Reliable, DurabilityKind::Volatile, 100};
    const EndpointQos w_tl{ReliabilityKind::Reliable, DurabilityKind::TransientLocal, 100};
    const EndpointQos r_tl{ReliabilityKind::Reliable, DurabilityKind::TransientLocal, 100};

    // TransientLocal writer + TransientLocal late joiner gets all 3 historical + 1 live sample.
    RtpsChannel tl_ch(w_tl, r_tl, false);
    tl_ch.publish("h1");
    tl_ch.publish("h2");
    tl_ch.publish("h3");
    require(tl_ch.delivered().empty(), "detached reader must not receive samples yet");
    tl_ch.attachLateJoiner();
    tl_ch.publish("live4");
    require(tl_ch.delivered().size() == 4, "TransientLocal late joiner must receive 3 hist + 1 live");
    require(tl_ch.delivered()[0].payload == "h1" && tl_ch.delivered()[3].payload == "live4",
            "TransientLocal delivery order mismatch");

    // Volatile writer + Volatile late joiner skips historical samples and receives only live4.
    RtpsChannel vol_ch(w_vol, r_vol, false);
    vol_ch.publish("h1");
    vol_ch.publish("h2");
    vol_ch.publish("h3");
    vol_ch.attachLateJoiner();
    vol_ch.publish("live4");
    require(vol_ch.delivered().size() == 1 && vol_ch.delivered()[0].payload == "live4",
            "Volatile late joiner must receive only live4");

    // Volatile writer -> TransientLocal reader is rejected by RxO.
    RtpsChannel vol_to_tl(w_vol, r_tl);
    vol_to_tl.publish("p1");
    require(!vol_to_tl.isCompatible() && vol_to_tl.delivered().empty(),
            "Volatile writer must reject TransientLocal reader");

    std::cout << "[day051 transient-local] tl_received=" << tl_ch.delivered().size()
              << " vol_received=" << vol_ch.delivered().size()
              << " vol_to_tl=rejected\n";
    return 0;
}

int runAllScenarios()
{
    if (runRxoQosCompatibilityScenario() != 0) return 1;
    if (runBestEffortVsReliableLossScenario() != 0) return 1;
    if (runTransientLocalLateJoinerScenario() != 0) return 1;
    return 0;
}
