#include "udp_shm_transports.hpp"

#include <stdexcept>

SensorFrame UdpLoopbackTransport::sendAndReceive(const SensorFrame& input, TransferReport& report)
{
    const std::size_t sz = input.payload.size();
    report = TransferReport{TransportKind::UdpLoopback, 0, 0, {}};

    // Stage 1: serialize user struct into socket send buffer.
    SensorFrame serialized = input;
    report.stages.push_back({"serialize_to_user_buf", sz});

    // Stage 2: copy into kernel send socket buffer.
    SensorFrame kernel_tx = serialized;
    report.stages.push_back({"copy_to_kernel_tx", sz});

    // Stage 3: loopback copy into kernel receive socket buffer.
    SensorFrame kernel_rx = kernel_tx;
    report.stages.push_back({"copy_to_kernel_rx", sz});

    // Stage 4: deserialize into reader user struct.
    SensorFrame reader_out = kernel_rx;
    report.stages.push_back({"deserialize_to_reader", sz});

    report.copy_count = report.stages.size();
    report.total_copied_bytes = report.copy_count * sz;
    return reader_out;
}

SharedMemTransport::SharedMemTransport(std::size_t ring_capacity)
    : capacity_(ring_capacity)
{
    if (ring_capacity == 0) {
        throw std::invalid_argument("ring_capacity must be positive");
    }
}

bool SharedMemTransport::push(const SensorFrame& input, TransferReport& report)
{
    if (ring_segment_.size() >= capacity_) {
        return false;
    }
    const std::size_t sz = input.payload.size();
    report.kind = TransportKind::SharedMemory;
    // Copy 1: writer buffer into shared-memory ring segment.
    ring_segment_.push_back(input);
    report.stages.push_back({"copy_writer_to_shm_ring", sz});
    report.copy_count += 1;
    report.total_copied_bytes += sz;
    return true;
}

std::optional<SensorFrame> SharedMemTransport::pop(TransferReport& report)
{
    if (ring_segment_.empty()) {
        return std::nullopt;
    }
    // Copy 2: shared-memory ring segment into reader-owned sample buffer.
    SensorFrame out = ring_segment_.front();
    ring_segment_.pop_front();
    const std::size_t sz = out.payload.size();
    report.kind = TransportKind::SharedMemory;
    report.stages.push_back({"copy_shm_ring_to_reader", sz});
    report.copy_count += 1;
    report.total_copied_bytes += sz;
    return out;
}

std::size_t SharedMemTransport::size() const
{
    return ring_segment_.size();
}
