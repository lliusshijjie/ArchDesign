#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class TransportKind {
    UdpLoopback,
    SharedMemory,
    DataSharing
};

struct CopyRecord {
    std::string stage;
    std::size_t bytes = 0;
};

struct SensorFrame {
    int64_t seq = 0;
    std::vector<std::uint8_t> payload;

    bool operator==(const SensorFrame& other) const
    {
        return seq == other.seq && payload == other.payload;
    }
};

struct TransferReport {
    TransportKind kind = TransportKind::UdpLoopback;
    std::size_t copy_count = 0;
    std::size_t total_copied_bytes = 0;
    std::vector<CopyRecord> stages;
};
