#pragma once

#include "recovery_types.hpp"

#include <cstdint>
#include <optional>
#include <vector>

class CheckpointCoordinator {
public:
    void completeCheckpoint(const CompletedCheckpoint& cp);
    void markNotifyDelivered(int64_t checkpoint_id);

    std::optional<CompletedCheckpoint> latestCompleted() const;
    std::size_t completedCount() const;

private:
    std::vector<CompletedCheckpoint> completed_;
};
