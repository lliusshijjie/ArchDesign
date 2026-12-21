#include "domain_participant.hpp"

#include <unordered_set>

DomainParticipant::DomainParticipant(int domain_id,
                                     std::string guid,
                                     std::string name,
                                     DiscoveryBus& bus)
    : info_{domain_id, std::move(guid), std::move(name)}, bus_(bus)
{
}

DomainParticipant::~DomainParticipant()
{
    if (joined_) {
        leaveDomain();
    }
}

void DomainParticipant::joinDomain()
{
    if (joined_) {
        return;
    }
    joined_ = true;
    bus_.registerParticipant(this);
    bus_.announceParticipant(info_);
}

void DomainParticipant::leaveDomain()
{
    if (!joined_) {
        return;
    }
    joined_ = false;
    bus_.announceParticipantLeft(info_);
    bus_.unregisterParticipant(this);
}

EndpointDescriptor DomainParticipant::createEndpoint(const std::string& endpoint_guid,
                                                     EndpointKind kind,
                                                     const std::string& topic_name,
                                                     const std::string& type_name,
                                                     const std::vector<std::string>& partitions)
{
    EndpointDescriptor ep{info_.domain_id, info_.guid, endpoint_guid, kind, topic_name, type_name, partitions};
    local_endpoints_.push_back(ep);

    // Try matching against already discovered remote endpoints.
    for (const auto& [remote_guid, remote_ep] : remote_endpoints_) {
        (void)remote_guid;
        const auto reason = checkMatch(ep, remote_ep);
        if (reason == MatchFailureReason::None) {
            const auto pair_key = std::make_pair(ep.endpoint_guid, remote_ep.endpoint_guid);
            if (active_matches_.insert(pair_key).second) {
                match_events_.push_back(
                    MatchEvent{true, ep.endpoint_guid, remote_ep.endpoint_guid, remote_ep.participant_guid});
            }
        } else {
            failure_log_.push_back(reason);
        }
    }

    if (joined_) {
        bus_.announceEndpoint(ep);
    }
    return ep;
}

void DomainParticipant::onRemoteParticipantJoined(const ParticipantInfo& remote)
{
    remote_participants_[remote.guid] = remote;
}

void DomainParticipant::onRemoteParticipantLeft(const std::string& remote_guid)
{
    remote_participants_.erase(remote_guid);
    for (auto it = remote_endpoints_.begin(); it != remote_endpoints_.end();) {
        if (it->second.participant_guid == remote_guid) {
            it = remote_endpoints_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = active_matches_.begin(); it != active_matches_.end();) {
        bool removed = false;
        for (const auto& ev : match_events_) {
            if (ev.matched && ev.local_endpoint_guid == it->first &&
                ev.remote_endpoint_guid == it->second && ev.remote_participant_guid == remote_guid) {
                match_events_.push_back(MatchEvent{false, it->first, it->second, remote_guid});
                it = active_matches_.erase(it);
                removed = true;
                break;
            }
        }
        if (!removed) {
            ++it;
        }
    }
}

void DomainParticipant::onRemoteEndpointDiscovered(const EndpointDescriptor& remote_ep)
{
    remote_endpoints_[remote_ep.endpoint_guid] = remote_ep;
    for (const auto& local_ep : local_endpoints_) {
        const auto reason = checkMatch(local_ep, remote_ep);
        if (reason == MatchFailureReason::None) {
            const auto pair_key = std::make_pair(local_ep.endpoint_guid, remote_ep.endpoint_guid);
            if (active_matches_.insert(pair_key).second) {
                match_events_.push_back(MatchEvent{
                    true, local_ep.endpoint_guid, remote_ep.endpoint_guid, remote_ep.participant_guid});
            }
        } else {
            failure_log_.push_back(reason);
        }
    }
}

bool DomainParticipant::partitionsCompatible(const std::vector<std::string>& a,
                                             const std::vector<std::string>& b)
{
    if (a.empty() && b.empty()) {
        return true;
    }
    if (a.empty() || b.empty()) {
        return false;
    }
    std::unordered_set<std::string> set_a(a.begin(), a.end());
    for (const auto& part : b) {
        if (set_a.count(part) != 0) {
            return true;
        }
    }
    return false;
}

MatchFailureReason DomainParticipant::checkMatch(const EndpointDescriptor& local,
                                                 const EndpointDescriptor& remote)
{
    if (local.domain_id != remote.domain_id) {
        return MatchFailureReason::DomainMismatch;
    }
    if (local.kind == remote.kind) {
        return MatchFailureReason::SameKind;
    }
    if (local.topic_name != remote.topic_name) {
        return MatchFailureReason::TopicMismatch;
    }
    if (local.type_name != remote.type_name) {
        return MatchFailureReason::TypeMismatch;
    }
    if (!partitionsCompatible(local.partitions, remote.partitions)) {
        return MatchFailureReason::PartitionMismatch;
    }
    return MatchFailureReason::None;
}

const ParticipantInfo& DomainParticipant::info() const
{
    return info_;
}

const std::vector<EndpointDescriptor>& DomainParticipant::localEndpoints() const
{
    return local_endpoints_;
}

std::size_t DomainParticipant::discoveredParticipantCount() const
{
    return remote_participants_.size();
}

std::size_t DomainParticipant::activeMatchCount() const
{
    return active_matches_.size();
}

const std::vector<MatchEvent>& DomainParticipant::matchEvents() const
{
    return match_events_;
}

const std::vector<MatchFailureReason>& DomainParticipant::failureLog() const
{
    return failure_log_;
}
