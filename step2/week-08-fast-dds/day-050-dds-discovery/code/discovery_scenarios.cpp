#include "discovery_scenarios.hpp"

#include "discovery_bus.hpp"
#include "domain_participant.hpp"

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

int runStartOrderScenario()
{
    // Case 1: Publisher starts first, Subscriber joins second.
    {
        DiscoveryBus bus;
        DomainParticipant pub(7, "P1", "publisher", bus);
        pub.joinDomain();
        pub.createEndpoint("W1", EndpointKind::Writer, "lidar/points", "PointCloud2", {"nav"});

        DomainParticipant sub(7, "P2", "subscriber", bus);
        sub.joinDomain();
        sub.createEndpoint("R1", EndpointKind::Reader, "lidar/points", "PointCloud2", {"nav"});

        require(pub.discoveredParticipantCount() == 1 && sub.discoveredParticipantCount() == 1,
                "writer-first PDP discovery must be symmetric");
        require(pub.activeMatchCount() == 1 && sub.activeMatchCount() == 1,
                "writer-first EDP matching must be symmetric");
    }

    // Case 2: Subscriber starts first, Publisher joins second.
    {
        DiscoveryBus bus;
        DomainParticipant sub(7, "P2", "subscriber", bus);
        sub.joinDomain();
        sub.createEndpoint("R1", EndpointKind::Reader, "lidar/points", "PointCloud2", {"nav"});

        DomainParticipant pub(7, "P1", "publisher", bus);
        pub.joinDomain();
        pub.createEndpoint("W1", EndpointKind::Writer, "lidar/points", "PointCloud2", {"nav"});

        require(pub.discoveredParticipantCount() == 1 && sub.discoveredParticipantCount() == 1,
                "reader-first PDP discovery must be symmetric");
        require(pub.activeMatchCount() == 1 && sub.activeMatchCount() == 1,
                "reader-first EDP matching must be symmetric");
    }

    std::cout << "[day050 start-order] writer_first=matched reader_first=matched\n";
    return 0;
}

int runMatchConditionsMatrixScenario()
{
    EndpointDescriptor base_w{0, "P1", "W1", EndpointKind::Writer, "cmd_vel", "Twist", {"robot_a", "sim"}};
    EndpointDescriptor ok_r{0, "P2", "R1", EndpointKind::Reader, "cmd_vel", "Twist", {"sim"}};
    EndpointDescriptor bad_domain{1, "P2", "R2", EndpointKind::Reader, "cmd_vel", "Twist", {"sim"}};
    EndpointDescriptor same_kind{0, "P2", "W2", EndpointKind::Writer, "cmd_vel", "Twist", {"sim"}};
    EndpointDescriptor bad_topic{0, "P2", "R3", EndpointKind::Reader, "odom", "Twist", {"sim"}};
    EndpointDescriptor bad_type{0, "P2", "R4", EndpointKind::Reader, "cmd_vel", "Pose", {"sim"}};
    EndpointDescriptor bad_part{0, "P2", "R5", EndpointKind::Reader, "cmd_vel", "Twist", {"robot_b"}};

    require(DomainParticipant::checkMatch(base_w, ok_r) == MatchFailureReason::None, "valid overlap must match");
    require(DomainParticipant::checkMatch(base_w, bad_domain) == MatchFailureReason::DomainMismatch,
            "domain mismatch expected");
    require(DomainParticipant::checkMatch(base_w, same_kind) == MatchFailureReason::SameKind,
            "same kind mismatch expected");
    require(DomainParticipant::checkMatch(base_w, bad_topic) == MatchFailureReason::TopicMismatch,
            "topic mismatch expected");
    require(DomainParticipant::checkMatch(base_w, bad_type) == MatchFailureReason::TypeMismatch,
            "type mismatch expected");
    require(DomainParticipant::checkMatch(base_w, bad_part) == MatchFailureReason::PartitionMismatch,
            "partition mismatch expected");

    // End-to-end check on isolated domain IDs.
    DiscoveryBus bus;
    DomainParticipant p1(0, "P1", "pub", bus);
    DomainParticipant p2(1, "P2", "other_domain_sub", bus);
    p1.joinDomain();
    p2.joinDomain();
    p1.createEndpoint("W1", EndpointKind::Writer, "cmd_vel", "Twist");
    p2.createEndpoint("R1", EndpointKind::Reader, "cmd_vel", "Twist");
    require(p1.discoveredParticipantCount() == 0 && p2.discoveredParticipantCount() == 0,
            "different domain IDs must stay isolated");

    std::cout << "[day050 match-matrix] all_6_rules_verified=1 domain_isolated=1\n";
    return 0;
}

int runParticipantLeaveUnmatchScenario()
{
    DiscoveryBus bus;
    DomainParticipant pub(0, "P1", "pub", bus);
    DomainParticipant sub(0, "P2", "sub", bus);
    pub.joinDomain();
    sub.joinDomain();
    pub.createEndpoint("W1", EndpointKind::Writer, "imu", "Imu");
    sub.createEndpoint("R1", EndpointKind::Reader, "imu", "Imu");
    require(sub.activeMatchCount() == 1, "expected initial match");

    pub.leaveDomain();
    require(sub.discoveredParticipantCount() == 0, "remote participant must be removed on leave");
    require(sub.activeMatchCount() == 0, "active match must be cleared on leave");

    bool saw_unmatch = false;
    for (const auto& ev : sub.matchEvents()) {
        if (!ev.matched && ev.remote_endpoint_guid == "W1") {
            saw_unmatch = true;
        }
    }
    require(saw_unmatch, "expected explicit unmatch event for departed writer");

    std::cout << "[day050 leave-unmatch] remaining_matches=0 unmatch_event=1\n";
    return 0;
}

int runAllScenarios()
{
    if (runStartOrderScenario() != 0) return 1;
    if (runMatchConditionsMatrixScenario() != 0) return 1;
    if (runParticipantLeaveUnmatchScenario() != 0) return 1;
    return 0;
}
