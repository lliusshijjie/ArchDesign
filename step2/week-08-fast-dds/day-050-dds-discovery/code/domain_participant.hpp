#pragma once

#include "discovery_bus.hpp"
#include "discovery_types.hpp"

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

class DomainParticipant {
public:
    DomainParticipant(int domain_id, std::string guid, std::string name, DiscoveryBus& bus);
    ~DomainParticipant();

    DomainParticipant(const DomainParticipant&) = delete;
    DomainParticipant& operator=(const DomainParticipant&) = delete;

    void joinDomain();
    void leaveDomain();

    EndpointDescriptor createEndpoint(const std::string& endpoint_guid,
                                      EndpointKind kind,
                                      const std::string& topic_name,
                                      const std::string& type_name,
                                      const std::vector<std::string>& partitions = {});

    void onRemoteParticipantJoined(const ParticipantInfo& remote);
    void onRemoteParticipantLeft(const std::string& remote_guid);
    void onRemoteEndpointDiscovered(const EndpointDescriptor& remote_ep);

    static MatchFailureReason checkMatch(const EndpointDescriptor& local,
                                         const EndpointDescriptor& remote);

    const ParticipantInfo& info() const;
    const std::vector<EndpointDescriptor>& localEndpoints() const;
    std::size_t discoveredParticipantCount() const;
    std::size_t activeMatchCount() const;
    const std::vector<MatchEvent>& matchEvents() const;
    const std::vector<MatchFailureReason>& failureLog() const;

private:
    static bool partitionsCompatible(const std::vector<std::string>& a,
                                     const std::vector<std::string>& b);

    ParticipantInfo info_;
    DiscoveryBus& bus_;
    bool joined_ = false;

    std::vector<EndpointDescriptor> local_endpoints_;
    std::map<std::string, ParticipantInfo> remote_participants_;
    std::map<std::string, EndpointDescriptor> remote_endpoints_;
    std::set<std::pair<std::string, std::string>> active_matches_;
    std::vector<MatchEvent> match_events_;
    std::vector<MatchFailureReason> failure_log_;
};
