#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

enum class LabCheckpointMode {
    Aligned,
    Unaligned
};

struct LabEvent {
    std::size_t partition = 0;
    std::string key;
    int64_t event_time_ms = 0;
    int64_t value = 0;
};

struct WindowOutput {
    std::string key;
    int64_t start_ms = 0;
    int64_t end_ms = 0;
    int64_t sum = 0;
    std::size_t count = 0;
    bool is_late_update = false;

    bool operator==(const WindowOutput& other) const
    {
        return key == other.key && start_ms == other.start_ms && end_ms == other.end_ms &&
               sum == other.sum && count == other.count && is_late_update == other.is_late_update;
    }
};

struct WindowPaneState {
    std::string key;
    int64_t start_ms = 0;
    int64_t end_ms = 0;
    int64_t sum = 0;
    std::size_t count = 0;
    bool fired = false;
};

struct PaneKey {
    std::string key;
    int64_t start_ms = 0;

    bool operator<(const PaneKey& other) const
    {
        if (start_ms != other.start_ms) {
            return start_ms < other.start_ms;
        }
        return key < other.key;
    }
};

struct TaskStateSnapshot {
    std::vector<int64_t> channel_watermarks;
    int64_t combined_watermark = INT64_MIN;
    std::map<PaneKey, WindowPaneState> panes;
    std::vector<LabEvent> side_output;
    std::vector<LabEvent> inflight_records;
};

struct JobCheckpoint {
    int64_t checkpoint_id = 0;
    LabCheckpointMode mode = LabCheckpointMode::Aligned;
    std::vector<std::size_t> source_offsets;
    std::vector<TaskStateSnapshot> task_snapshots;
    int64_t pre_committed_tx_id = -1;
    int64_t alignment_ticks = 0;
    std::size_t inflight_persisted = 0;
    bool notify_delivered = false;
};

struct LabMetrics {
    std::size_t events_processed = 0;
    std::size_t windows_emitted = 0;
    std::size_t late_dropped = 0;
    std::size_t checkpoints_completed = 0;
    std::size_t crashes_recovered = 0;
};
