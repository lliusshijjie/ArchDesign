#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

enum class LabReliability {
    BestEffort = 0,
    Reliable = 1
};

enum class LabDurability {
    Volatile = 0,
    TransientLocal = 1
};

struct RealtimeQos {
    LabReliability reliability = LabReliability::Reliable;
    LabDurability durability = LabDurability::Volatile;
    int64_t deadline_ms = 100;
    int64_t liveliness_lease_ms = 400;
};

struct RealtimeFrame {
    int64_t seq = 0;
    int64_t timestamp_ms = 0;
    std::string payload;
};

struct DiscoveryRecord {
    int domain_id = 0;
    std::string id;
    std::string topic;
    std::string type;
    RealtimeQos qos;
};

struct RealtimeMetrics {
    std::size_t matched_subscribers = 0;
    std::size_t qos_rejections = 0;
    std::size_t frames_published = 0;
    std::size_t payload_copies = 0;
    std::size_t loan_exhaustions = 0;
    int64_t deadline_missed = 0;
    int liveliness_alive = 1;
    int liveliness_not_alive = 0;
};
