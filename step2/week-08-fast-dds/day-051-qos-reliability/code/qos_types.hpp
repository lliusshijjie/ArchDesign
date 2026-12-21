#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class ReliabilityKind {
    BestEffort = 0,
    Reliable = 1
};

enum class DurabilityKind {
    Volatile = 0,
    TransientLocal = 1
};

enum class QosPolicyId {
    Reliability,
    Durability,
    Deadline
};

struct EndpointQos {
    ReliabilityKind reliability = ReliabilityKind::BestEffort;
    DurabilityKind durability = DurabilityKind::Volatile;
    int64_t deadline_ms = 1000;
};

struct CompatibilityResult {
    bool compatible = true;
    std::vector<QosPolicyId> incompatible_policies;
};

struct RtpsSample {
    int64_t seq = 0;
    std::string payload;
};
