#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class EndpointKind {
    Writer,
    Reader
};

enum class MatchFailureReason {
    None,
    DomainMismatch,
    SameKind,
    TopicMismatch,
    TypeMismatch,
    PartitionMismatch
};

struct ParticipantInfo {
    int domain_id = 0;
    std::string guid;
    std::string name;
};

struct EndpointDescriptor {
    int domain_id = 0;
    std::string participant_guid;
    std::string endpoint_guid;
    EndpointKind kind = EndpointKind::Writer;
    std::string topic_name;
    std::string type_name;
    std::vector<std::string> partitions;
};

struct MatchEvent {
    bool matched = false;
    std::string local_endpoint_guid;
    std::string remote_endpoint_guid;
    std::string remote_participant_guid;
};
