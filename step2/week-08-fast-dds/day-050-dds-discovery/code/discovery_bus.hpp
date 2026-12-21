#pragma once

#include "discovery_types.hpp"

#include <vector>

class DomainParticipant;

class DiscoveryBus {
public:
    void registerParticipant(DomainParticipant* participant);
    void unregisterParticipant(DomainParticipant* participant);

    void announceParticipant(const ParticipantInfo& info);
    void announceParticipantLeft(const ParticipantInfo& info);
    void announceEndpoint(const EndpointDescriptor& endpoint);

private:
    std::vector<DomainParticipant*> participants_;
};
