#include "data_sharing_pool.hpp"

#include <stdexcept>

DataSharingPool::DataSharingPool(std::size_t num_slots)
    : slots_(num_slots)  // Fixed allocation; never resized so slot pointers stay stable.
{
    if (num_slots == 0) {
        throw std::invalid_argument("num_slots must be positive");
    }
}

SensorFrame* DataSharingPool::acquireWriterSlot(std::size_t slot_index)
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    return &slots_[slot_index];
}

const SensorFrame* DataSharingPool::publishZeroCopy(std::size_t slot_index,
                                                    TransferReport& report) const
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    report.kind = TransportKind::DataSharing;
    report.copy_count = 0;
    report.total_copied_bytes = 0;
    return &slots_[slot_index];
}

std::size_t DataSharingPool::slotCount() const
{
    return slots_.size();
}
