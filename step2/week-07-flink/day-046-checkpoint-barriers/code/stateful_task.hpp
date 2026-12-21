#pragma once

#include "aligned_barrier_handler.hpp"
#include "barrier_types.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

class StatefulTask {
public:
    explicit StatefulTask(std::size_t num_channels);

    void ingest(const StreamItem& item);

    int64_t stateValue(const std::string& key) const;
    const std::vector<OperatorStateSnapshot>& completedSnapshots() const;
    const std::vector<int64_t>& abortedCheckpoints() const;
    const std::vector<int64_t>& emittedBarriers() const;
    const AlignedBarrierHandler& handler() const;

private:
    std::map<std::string, int64_t> sums_;
    std::vector<OperatorStateSnapshot> completed_snapshots_;
    std::vector<int64_t> aborted_checkpoints_;
    std::vector<int64_t> emitted_barriers_;
    AlignedBarrierHandler handler_;
};
