#pragma once

#include "lab_types.hpp"

#include <optional>
#include <vector>

class PartitionedReplaySource {
public:
    explicit PartitionedReplaySource(std::size_t num_partitions);

    void append(const LabEvent& event);
    bool hasNext(std::size_t partition) const;
    bool hasAnyNext() const;
    std::optional<LabEvent> poll(std::size_t partition);

    std::size_t remainingCount(std::size_t partition) const;
    std::vector<LabEvent> peekRemaining(std::size_t partition) const;

    std::vector<std::size_t> snapshotOffsets() const;
    void restoreOffsets(const std::vector<std::size_t>& offsets);

private:
    std::vector<std::vector<LabEvent>> partitions_;
    std::vector<std::size_t> offsets_;
};
