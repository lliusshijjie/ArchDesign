#pragma once

#include "lab_types.hpp"
#include "partitioned_source.hpp"
#include "transactional_sink_store.hpp"
#include "window_state_task.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class MiniFlinkJob {
public:
    MiniFlinkJob(std::size_t num_partitions,
                 std::size_t num_task_slots,
                 int64_t window_size_ms,
                 int64_t out_of_orderness_ms,
                 int64_t allowed_lateness_ms,
                 int max_parallelism = 128);

    void addEvent(const LabEvent& event);
    int subtaskForKey(const std::string& key) const;

    // Poll one event from a partition (returns false if exhausted).
    bool stepPartition(std::size_t partition);
    void drainToEndOfStream();

    // Trigger checkpoint across all tasks; optionally simulate slow channel for alignment metrics.
    JobCheckpoint triggerCheckpoint(LabCheckpointMode mode,
                                    bool deliver_notify = true,
                                    std::size_t slow_partition_lag = 0);

    // Recover job from the latest completed checkpoint.
    void restoreFromLatestCheckpoint();

    const std::vector<WindowOutput>& committedOutputs() const;
    const LabMetrics& metrics() const;
    std::size_t totalSideOutputCount() const;
    std::size_t abortedTxCount() const;
    const std::optional<JobCheckpoint>& latestCheckpoint() const;

private:
    static std::uint64_t hashKey(const std::string& key);
    void emitOutputs(const std::vector<WindowOutput>& outputs);

    std::size_t num_partitions_ = 0;
    std::size_t num_task_slots_ = 0;
    int max_parallelism_ = 128;

    PartitionedReplaySource source_;
    std::vector<WindowStateTask> tasks_;
    TransactionalSinkStore sink_;

    int64_t next_checkpoint_id_ = 1;
    std::optional<JobCheckpoint> latest_checkpoint_;
    LabMetrics metrics_;
};
