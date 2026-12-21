#pragma once

#include "transport_types.hpp"

#include <deque>
#include <optional>
#include <vector>

class UdpLoopbackTransport {
public:
    SensorFrame sendAndReceive(const SensorFrame& input, TransferReport& report);
};

class SharedMemTransport {
public:
    explicit SharedMemTransport(std::size_t ring_capacity);

    bool push(const SensorFrame& input, TransferReport& report);
    std::optional<SensorFrame> pop(TransferReport& report);
    std::size_t size() const;

private:
    std::size_t capacity_ = 4;
    std::deque<SensorFrame> ring_segment_;
};
