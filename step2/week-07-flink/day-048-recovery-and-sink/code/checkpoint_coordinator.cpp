#include "checkpoint_coordinator.hpp"

#include <stdexcept>

void CheckpointCoordinator::completeCheckpoint(const CompletedCheckpoint& cp)
{
    if (!completed_.empty() && cp.checkpoint_id <= completed_.back().checkpoint_id) {
        throw std::invalid_argument("checkpoint ids must strictly increase");
    }
    completed_.push_back(cp);
}

void CheckpointCoordinator::markNotifyDelivered(int64_t checkpoint_id)
{
    for (auto& cp : completed_) {
        if (cp.checkpoint_id == checkpoint_id) {
            cp.notify_delivered = true;
            return;
        }
    }
    throw std::out_of_range("unknown checkpoint id: " + std::to_string(checkpoint_id));
}

std::optional<CompletedCheckpoint> CheckpointCoordinator::latestCompleted() const
{
    if (completed_.empty()) {
        return std::nullopt;
    }
    return completed_.back();
}

std::size_t CheckpointCoordinator::completedCount() const
{
    return completed_.size();
}
