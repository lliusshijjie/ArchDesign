#include "partitioned_source.hpp"

#include <stdexcept>

PartitionedReplaySource::PartitionedReplaySource(std::size_t num_partitions)
    : partitions_(num_partitions), offsets_(num_partitions, 0)
{
    if (num_partitions == 0) {
        throw std::invalid_argument("num_partitions must be positive");
    }
}

void PartitionedReplaySource::append(const LabEvent& event)
{
    if (event.partition >= partitions_.size()) {
        throw std::out_of_range("partition index out of range");
    }
    partitions_[event.partition].push_back(event);
}

bool PartitionedReplaySource::hasNext(std::size_t partition) const
{
    if (partition >= partitions_.size()) {
        throw std::out_of_range("partition index out of range");
    }
    return offsets_[partition] < partitions_[partition].size();
}

bool PartitionedReplaySource::hasAnyNext() const
{
    for (std::size_t p = 0; p < partitions_.size(); ++p) {
        if (hasNext(p)) {
            return true;
        }
    }
    return false;
}

std::optional<LabEvent> PartitionedReplaySource::poll(std::size_t partition)
{
    if (!hasNext(partition)) {
        return std::nullopt;
    }
    return partitions_[partition][offsets_[partition]++];
}

std::size_t PartitionedReplaySource::remainingCount(std::size_t partition) const
{
    if (partition >= partitions_.size()) {
        throw std::out_of_range("partition index out of range");
    }
    return partitions_[partition].size() - offsets_[partition];
}

std::vector<LabEvent> PartitionedReplaySource::peekRemaining(std::size_t partition) const
{
    if (partition >= partitions_.size()) {
        throw std::out_of_range("partition index out of range");
    }
    std::vector<LabEvent> out;
    for (std::size_t i = offsets_[partition]; i < partitions_[partition].size(); ++i) {
        out.push_back(partitions_[partition][i]);
    }
    return out;
}

std::vector<std::size_t> PartitionedReplaySource::snapshotOffsets() const
{
    return offsets_;
}

void PartitionedReplaySource::restoreOffsets(const std::vector<std::size_t>& offsets)
{
    if (offsets.size() != offsets_.size()) {
        throw std::invalid_argument("offset snapshot size mismatch");
    }
    offsets_ = offsets;
}
