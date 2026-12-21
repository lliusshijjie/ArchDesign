#include "discovery_bus.hpp"

#include "domain_participant.hpp"

#include <algorithm>

void DiscoveryBus::registerParticipant(DomainParticipant* participant)
{
    if (participant == nullptr) {
        return;
    }
    participants_.push_back(participant);
}

void DiscoveryBus::unregisterParticipant(DomainParticipant* participant)
{
    participants_.erase(
        std::remove(participants_.begin(), participants_.end(), participant),
        participants_.end());
}

void DiscoveryBus::announceParticipant(const ParticipantInfo& info)
{
    // Deliver PDP announcements only within the same domain_id.
    for (auto* peer : participants_) {
        if (peer->info().guid == info.guid) {
            continue;
        }
        if (peer->info().domain_id == info.domain_id) {
            peer->onRemoteParticipantJoined(info);
            // Existing peer replies with its own PDP + EDP announcements.
            for (auto* joiner : participants_) {
                if (joiner->info().guid == info.guid && joiner->info().domain_id == peer->info().domain_id) {
                    joiner->onRemoteParticipantJoined(peer->info());
                    for (const auto& ep : peer->localEndpoints()) {
                        joiner->onRemoteEndpointDiscovered(ep);
                    }
                }
            }
        }
    }
}

void DiscoveryBus::announceParticipantLeft(const ParticipantInfo& info)
{
    for (auto* peer : participants_) {
        if (peer->info().guid == info.guid) {
            continue;
        }
        if (peer->info().domain_id == info.domain_id) {
            peer->onRemoteParticipantLeft(info.guid);
        }
    }
}

void DiscoveryBus::announceEndpoint(const EndpointDescriptor& endpoint)
{
    for (auto* peer : participants_) {
        if (peer->info().guid == endpoint.participant_guid) {
            continue;
        }
        if (peer->info().domain_id == endpoint.domain_id) {
            peer->onRemoteEndpointDiscovered(endpoint);
        }
    }
}
