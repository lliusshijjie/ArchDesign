#include "stateful_task.hpp"

StatefulTask::StatefulTask(std::size_t num_channels)
    : handler_(num_channels,
               AlignedBarrierHandler::Callbacks{
                   [this](const StreamItem& rec) { sums_[rec.key] += rec.value; },
                   [this](int64_t cid, int64_t align_ticks, std::size_t buffered_records) {
                       completed_snapshots_.push_back(
                           OperatorStateSnapshot{cid, sums_, align_ticks, buffered_records});
                   },
                   [this](int64_t aborted_cid) { aborted_checkpoints_.push_back(aborted_cid); },
                   [this](int64_t cid) { emitted_barriers_.push_back(cid); }})
{
}

void StatefulTask::ingest(const StreamItem& item)
{
    handler_.processItem(item);
}

int64_t StatefulTask::stateValue(const std::string& key) const
{
    const auto it = sums_.find(key);
    return (it == sums_.end()) ? 0 : it->second;
}

const std::vector<OperatorStateSnapshot>& StatefulTask::completedSnapshots() const
{
    return completed_snapshots_;
}

const std::vector<int64_t>& StatefulTask::abortedCheckpoints() const
{
    return aborted_checkpoints_;
}

const std::vector<int64_t>& StatefulTask::emittedBarriers() const
{
    return emitted_barriers_;
}

const AlignedBarrierHandler& StatefulTask::handler() const
{
    return handler_;
}
