#include "transport_scenarios.hpp"

#include "data_sharing_pool.hpp"
#include "udp_shm_transports.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool cond, const std::string& msg)
{
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

SensorFrame makeFrame(int64_t seq, std::size_t payload_bytes)
{
    SensorFrame frame;
    frame.seq = seq;
    frame.payload.resize(payload_bytes);
    for (std::size_t i = 0; i < payload_bytes; ++i) {
        frame.payload[i] = static_cast<std::uint8_t>((seq + i) & 0xffU);
    }
    return frame;
}

}  // namespace

int runCopyCountComparisonScenario()
{
    constexpr std::size_t kPayloadBytes = 4096;
    const SensorFrame src = makeFrame(42, kPayloadBytes);

    UdpLoopbackTransport udp;
    TransferReport udp_rep;
    const SensorFrame udp_out = udp.sendAndReceive(src, udp_rep);
    require(udp_out == src, "UDP loopback payload mismatch");
    require(udp_rep.copy_count == 4 && udp_rep.total_copied_bytes == 4 * kPayloadBytes,
            "UDP loopback must perform 4 payload copies");

    SharedMemTransport shm(2);
    TransferReport shm_rep;
    require(shm.push(src, shm_rep), "SHM push failed");
    const auto shm_out = shm.pop(shm_rep);
    require(shm_out.has_value() && *shm_out == src, "SHM payload mismatch");
    require(shm_rep.copy_count == 2 && shm_rep.total_copied_bytes == 2 * kPayloadBytes,
            "SHM transport must perform 2 payload copies");

    DataSharingPool ds(2);
    SensorFrame* w_slot = ds.acquireWriterSlot(0);
    *w_slot = src;
    TransferReport ds_rep;
    const SensorFrame* ds_out = ds.publishZeroCopy(0, ds_rep);
    require(*ds_out == src, "Data-Sharing payload mismatch");
    require(ds_rep.copy_count == 0 && ds_rep.total_copied_bytes == 0,
            "Data-Sharing must perform 0 payload copies");

    std::cout << "[day053 copy-compare] udp=" << udp_rep.copy_count
              << " shm=" << shm_rep.copy_count
              << " data_sharing=" << ds_rep.copy_count << "\n";
    return 0;
}

int runShmRingDeliveryScenario()
{
    SharedMemTransport shm(4);
    TransferReport rep;

    // Fill ring and verify backpressure on overflow.
    for (int64_t seq = 1; seq <= 4; ++seq) {
        require(shm.push(makeFrame(seq, 256), rep), "expected push to succeed");
    }
    require(!shm.push(makeFrame(5, 256), rep), "full ring must reject 5th frame");

    // Stream 8 more frames with interleaved pops to verify wrap-around integrity.
    int64_t next_expected = 1;
    for (int64_t seq = 5; seq <= 12; ++seq) {
        const auto popped = shm.pop(rep);
        require(popped.has_value() && popped->seq == next_expected, "ring wrap-around order error");
        ++next_expected;
        require(shm.push(makeFrame(seq, 256), rep), "push after pop must succeed");
    }
    while (shm.size() > 0) {
        const auto popped = shm.pop(rep);
        require(popped.has_value() && popped->seq == next_expected, "ring drain order error");
        ++next_expected;
    }
    require(next_expected == 13, "expected all 12 frames delivered");

    std::cout << "[day053 shm-ring] delivered=12 overflow_detected=1\n";
    return 0;
}

int runDataSharingZeroCopyAddressScenario()
{
    DataSharingPool pool(4);
    SensorFrame* writer_ptr = pool.acquireWriterSlot(2);
    *writer_ptr = makeFrame(7, 1024);

    TransferReport rep1;
    TransferReport rep2;
    const SensorFrame* reader1_ptr = pool.publishZeroCopy(2, rep1);
    const SensorFrame* reader2_ptr = pool.publishZeroCopy(2, rep2);

    require(reader1_ptr == writer_ptr && reader2_ptr == writer_ptr,
            "both readers must observe the exact same slot address as writer");
    require(rep1.copy_count == 0 && rep2.copy_count == 0,
            "fan-out must perform zero payload copies");

    std::cout << "[day053 zero-copy-addr] addr_match=1 fanout_copies=0\n";
    return 0;
}

int runAllScenarios()
{
    if (runCopyCountComparisonScenario() != 0) return 1;
    if (runShmRingDeliveryScenario() != 0) return 1;
    if (runDataSharingZeroCopyAddressScenario() != 0) return 1;
    return 0;
}
