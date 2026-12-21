#pragma once

#include "transport_types.hpp"

#include <cstddef>
#include <vector>

class DataSharingPool {
public:
    explicit DataSharingPool(std::size_t num_slots);

    // Returns pointer to pre-allocated slot for in-place writer construction.
    SensorFrame* acquireWriterSlot(std::size_t slot_index);

    // Fan out zero-copy read pointer to reader without copying payload bytes.
    const SensorFrame* publishZeroCopy(std::size_t slot_index, TransferReport& report) const;

    std::size_t slotCount() const;

private:
    std::vector<SensorFrame> slots_;
};
