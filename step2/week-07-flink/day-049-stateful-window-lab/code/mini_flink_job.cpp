#include "mini_flink_job.hpp"

#include <stdexcept>

MiniFlinkJob::MiniFlinkJob(std::size_t num_partitions,
                           std::size_t num_task_slots,
                           int64_t window_size_ms,
                           int64_t out_of_orderness_ms,
                           int64_t allowed_lateness_ms,
                           int max_parallelism)
    : num_partitions_(num_partitions),
      num_task_slots_(num_task_slots),
      max_parallelism_(max_parallelism),
      source_(num_partitions)
{
    if (num_task_slots == 0 || max_parallelism <= 0) {
        throw std::invalid_argument("invalid job parallelism configuration");
    }
    tasks_.reserve(num_task_slots);
    for (std::size_t i = 0; i < num_task_slots; ++i) {
        tasks_.emplace_back(
            num_partitions, window_size_ms, out_of_orderness_ms, allowed_lateness_ms);
    }
}

std::uint64_t MiniFlinkJob::hashKey(const std::string& key)
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char ch : key) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    hash ^= hash >> 33;
    hash *= 0xff51afd7ed558ccdULL;
    hash ^= hash >> 33;
    return hash;
}

int MiniFlinkJob::subtaskForKey(const std::string& key) const
{
    const int kg = static_cast<int>(hashKey(key) % static_cast<std::uint64_t>(max_parallelism_));
    return static_cast<int>(
        (static_cast<std::int64_t>(kg) * static_cast<std::int64_t>(num_task_slots_)) /
        static_cast<std::int64_t>(max_parallelism_));
}

void MiniFlinkJob::addEvent(const LabEvent& event)
{
    source_.append(event);
}

void MiniFlinkJob::emitOutputs(const std::vector<WindowOutput>& outputs)
{
    for (const auto& out : outputs) {
        sink_.write(out);
        ++metrics_.windows_emitted;
    }
}

bool MiniFlinkJob::stepPartition(std::size_t partition)
{
    const auto ev = source_.poll(partition);
    if (!ev.has_value()) {
        return false;
    }
    const int slot = subtaskForKey(ev->key);
    auto emitted = tasks_[static_cast<std::size_t>(slot)].processEvent(*ev);
    emitOutputs(emitted);
    ++metrics_.events_processed;
    return true;
}

void MiniFlinkJob::drainToEndOfStream()
{
    while (source_.hasAnyNext()) {
        for (std::size_t p = 0; p < num_partitions_; ++p) {
            (void)stepPartition(p);
        }
    }
    for (auto& task : tasks_) {
        emitOutputs(task.flushEndOfStream());
    }
    const int64_t tx_id = sink_.preCommit();
    sink_.commit(tx_id);
    metrics_.late_dropped = totalSideOutputCount();
}

JobCheckpoint MiniFlinkJob::triggerCheckpoint(LabCheckpointMode mode,
                                              bool deliver_notify,
                                              std::size_t slow_partition_lag)
{
    JobCheckpoint cp;
    cp.checkpoint_id = next_checkpoint_id_++;
    cp.mode = mode;
    cp.source_offsets = source_.snapshotOffsets();

    std::size_t inflight_count = 0;
    if (mode == LabCheckpointMode::Unaligned) {
        cp.alignment_ticks = 0;
        for (std::size_t p = 0; p < num_partitions_; ++p) {
            inflight_count += source_.remainingCount(p);
        }
    } else {
        cp.alignment_ticks = static_cast<int64_t>(slow_partition_lag);
    }
    cp.inflight_persisted = inflight_count;

    // Distribute snapshots per task; unaligned mode records pending in-flight counts as metadata.
    // Exact replay on restore uses source_offsets (single source-of-truth boundary) to guarantee
    // zero loss and zero duplication.
    cp.task_snapshots.reserve(num_task_slots_);
    for (const auto& task : tasks_) {
        cp.task_snapshots.push_back(task.snapshot());
    }
    cp.pre_committed_tx_id = sink_.preCommit();

    if (deliver_notify) {
        sink_.commit(cp.pre_committed_tx_id);
        cp.notify_delivered = true;
    }

    latest_checkpoint_ = cp;
    ++metrics_.checkpoints_completed;
    return cp;
}

void MiniFlinkJob::restoreFromLatestCheckpoint()
{
    if (!latest_checkpoint_.has_value()) {
        throw std::logic_error("no completed checkpoint available for recovery");
    }
    const JobCheckpoint& cp = *latest_checkpoint_;
    source_.restoreOffsets(cp.source_offsets);
    for (std::size_t i = 0; i < num_task_slots_; ++i) {
        tasks_[i].restore(cp.task_snapshots[i]);
    }
    sink_.recover(cp.pre_committed_tx_id);
    latest_checkpoint_->notify_delivered = true;
    ++metrics_.crashes_recovered;
}

const std::vector<WindowOutput>& MiniFlinkJob::committedOutputs() const
{
    return sink_.committedOutputs();
}

const LabMetrics& MiniFlinkJob::metrics() const
{
    return metrics_;
}

std::size_t MiniFlinkJob::totalSideOutputCount() const
{
    std::size_t total = 0;
    for (const auto& task : tasks_) {
        total += task.sideOutputCount();
    }
    return total;
}

std::size_t MiniFlinkJob::abortedTxCount() const
{
    return sink_.abortedTxCount();
}

const std::optional<JobCheckpoint>& MiniFlinkJob::latestCheckpoint() const
{
    return latest_checkpoint_;
}
