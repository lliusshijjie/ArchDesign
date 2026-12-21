#include "aligned_barrier_handler.hpp"

#include <stdexcept>

AlignedBarrierHandler::AlignedBarrierHandler(std::size_t num_channels, Callbacks callbacks)
    : num_channels_(num_channels),
      callbacks_(std::move(callbacks)),
      blocked_channels_(num_channels, false),
      channel_buffers_(num_channels)
{
    if (num_channels == 0) {
        throw std::invalid_argument("num_channels must be positive");
    }
}

void AlignedBarrierHandler::processItem(const StreamItem& item)
{
    if (item.channel >= num_channels_) {
        throw std::out_of_range("channel index out of range");
    }
    if (item.kind == ItemKind::Barrier) {
        handleBarrier(item);
        return;
    }

    if (blocked_channels_[item.channel]) {
        channel_buffers_[item.channel].push_back(item);
        drain_order_.push_back(item);
        ++buffered_during_alignment_;
        return;
    }
    callbacks_.on_record(item);
}

void AlignedBarrierHandler::handleBarrier(const StreamItem& item)
{
    const int64_t cid = item.checkpoint_id;
    if (cid <= 0) {
        throw std::invalid_argument("checkpoint_id must be positive");
    }

    if (active_checkpoint_id_ == 0) {
        active_checkpoint_id_ = cid;
        start_tick_ = item.arrival_tick;
    } else if (cid < active_checkpoint_id_) {
        // Stale barrier from an already superseded checkpoint.
        return;
    } else if (cid > active_checkpoint_id_) {
        // Newer checkpoint arrived before older one finished aligning: abort older one.
        const int64_t aborted_cid = active_checkpoint_id_;
        if (callbacks_.on_checkpoint_abort) {
            callbacks_.on_checkpoint_abort(aborted_cid);
        }
        drainAllBuffers();
        resetAlignmentState();
        active_checkpoint_id_ = cid;
        start_tick_ = item.arrival_tick;
    }

    if (blocked_channels_[item.channel]) {
        return;
    }
    blocked_channels_[item.channel] = true;
    ++num_barriers_received_;

    if (num_barriers_received_ == num_channels_) {
        const int64_t align_ticks = item.arrival_tick - start_tick_;
        const std::size_t buffered = buffered_during_alignment_;
        callbacks_.on_checkpoint_trigger(active_checkpoint_id_, align_ticks, buffered);
        if (callbacks_.on_emit_barrier) {
            callbacks_.on_emit_barrier(active_checkpoint_id_);
        }
        drainAllBuffers();
        resetAlignmentState();
    }
}

void AlignedBarrierHandler::drainAllBuffers()
{
    for (auto& buf : channel_buffers_) {
        buf.clear();
    }
    std::deque<StreamItem> pending;
    pending.swap(drain_order_);
    for (const auto& rec : pending) {
        callbacks_.on_record(rec);
    }
}

void AlignedBarrierHandler::resetAlignmentState()
{
    active_checkpoint_id_ = 0;
    start_tick_ = 0;
    num_barriers_received_ = 0;
    buffered_during_alignment_ = 0;
    std::fill(blocked_channels_.begin(), blocked_channels_.end(), false);
}

bool AlignedBarrierHandler::isAligning() const
{
    return active_checkpoint_id_ != 0;
}

int64_t AlignedBarrierHandler::activeCheckpointId() const
{
    return active_checkpoint_id_;
}

std::size_t AlignedBarrierHandler::blockedChannelCount() const
{
    std::size_t count = 0;
    for (bool blocked : blocked_channels_) {
        if (blocked) {
            ++count;
        }
    }
    return count;
}

std::size_t AlignedBarrierHandler::totalBufferedRecords() const
{
    return drain_order_.size();
}

ChannelStats AlignedBarrierHandler::channelStats(std::size_t channel) const
{
    if (channel >= num_channels_) {
        throw std::out_of_range("channel index out of range");
    }
    return ChannelStats{blocked_channels_[channel], channel_buffers_[channel].size()};
}
