#pragma once

#include "barrier_types.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

class AlignedBarrierHandler {
public:
    struct Callbacks {
        std::function<void(const StreamItem&)> on_record;
        std::function<void(int64_t cid, int64_t alignment_ticks, std::size_t buffered_records)>
            on_checkpoint_trigger;
        std::function<void(int64_t aborted_cid)> on_checkpoint_abort;
        std::function<void(int64_t cid)> on_emit_barrier;
    };

    AlignedBarrierHandler(std::size_t num_channels, Callbacks callbacks);

    void processItem(const StreamItem& item);

    bool isAligning() const;
    int64_t activeCheckpointId() const;
    std::size_t blockedChannelCount() const;
    std::size_t totalBufferedRecords() const;
    ChannelStats channelStats(std::size_t channel) const;

private:
    void handleBarrier(const StreamItem& item);
    void drainAllBuffers();
    void resetAlignmentState();

    std::size_t num_channels_ = 0;
    Callbacks callbacks_;

    int64_t active_checkpoint_id_ = 0;
    int64_t start_tick_ = 0;
    std::size_t num_barriers_received_ = 0;
    std::size_t buffered_during_alignment_ = 0;
    std::vector<bool> blocked_channels_;
    std::vector<std::deque<StreamItem>> channel_buffers_;
    std::deque<StreamItem> drain_order_;
};
