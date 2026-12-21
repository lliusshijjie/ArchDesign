#include "unaligned_barrier_handler.hpp"

#include <stdexcept>

UnalignedBarrierHandler::UnalignedBarrierHandler(std::size_t num_channels,
                                                 CheckpointMode mode,
                                                 int64_t aligned_timeout_ticks)
    : num_channels_(num_channels),
      mode_(mode),
      aligned_timeout_ticks_(aligned_timeout_ticks),
      inputs_(num_channels),
      barrier_seen_(num_channels, false),
      overtaken_barriers_(num_channels, false)
{
    if (num_channels == 0) {
        throw std::invalid_argument("num_channels must be positive");
    }
}

void UnalignedBarrierHandler::enqueueInput(std::size_t channel, const ChannelItem& item)
{
    if (channel >= num_channels_) {
        throw std::out_of_range("channel out of range");
    }
    inputs_[channel].push(item);
}

void UnalignedBarrierHandler::enqueuePendingOutput(const ChannelRecord& rec)
{
    output_buffer_.push_back(rec);
}

void UnalignedBarrierHandler::applyRecord(const ChannelRecord& rec)
{
    operator_state_[rec.key] += rec.value;
    emitted_outputs_.push_back(rec);
}

bool UnalignedBarrierHandler::pollChannel(std::size_t channel, int64_t tick)
{
    if (channel >= num_channels_) {
        throw std::out_of_range("channel out of range");
    }
    if (inputs_[channel].empty()) {
        return false;
    }
    // In aligned mode, block channels that have already delivered the active barrier.
    if (active_cid_ != 0 && !using_unaligned_ && barrier_seen_[channel]) {
        return false;
    }

    const ChannelItem item = inputs_[channel].pop();
    if (!item.is_barrier) {
        applyRecord(item.record);
        return true;
    }

    const int64_t cid = item.checkpoint_id;
    // Ignore stale barriers already captured when overtaking in unaligned mode.
    if (overtaken_barriers_[channel]) {
        overtaken_barriers_[channel] = false;
        return true;
    }

    if (active_cid_ == 0) {
        active_cid_ = cid;
        start_tick_ = tick;
        using_unaligned_ = (mode_ == CheckpointMode::Unaligned);
    }
    if (cid != active_cid_) {
        return true;
    }

    if (using_unaligned_) {
        barrier_seen_[channel] = true;
        finalizeUnalignedSnapshot(cid, tick, false);
        return true;
    }

    if (!barrier_seen_[channel]) {
        barrier_seen_[channel] = true;
        ++barriers_received_;
    }
    if (barriers_received_ == num_channels_) {
        finalizeAlignedSnapshot(cid, tick);
    }
    return true;
}

void UnalignedBarrierHandler::checkTimeout(int64_t tick)
{
    if (active_cid_ == 0 || using_unaligned_) {
        return;
    }
    if (mode_ != CheckpointMode::AlternatingWithTimeout) {
        return;
    }
    if (tick - start_tick_ >= aligned_timeout_ticks_) {
        using_unaligned_ = true;
        finalizeUnalignedSnapshot(active_cid_, tick, true);
    }
}

void UnalignedBarrierHandler::finalizeAlignedSnapshot(int64_t cid, int64_t end_tick)
{
    UnalignedSnapshot snap;
    snap.checkpoint_id = cid;
    snap.operator_state = operator_state_;
    snap.inflight_input_buffers.resize(num_channels_);
    snap.alignment_ticks = end_tick - start_tick_;
    snap.inflight_persisted = 0;
    snap.switched_to_unaligned = false;

    completed_snapshots_.push_back(std::move(snap));
    emitted_barriers_.push_back(cid);
    resetActiveState();
}

void UnalignedBarrierHandler::finalizeUnalignedSnapshot(int64_t cid, int64_t end_tick, bool switched)
{
    UnalignedSnapshot snap;
    snap.checkpoint_id = cid;
    snap.operator_state = operator_state_;
    snap.inflight_input_buffers.resize(num_channels_);
    snap.alignment_ticks = end_tick - start_tick_;
    snap.switched_to_unaligned = switched;

    std::size_t persisted = 0;
    for (std::size_t ch = 0; ch < num_channels_; ++ch) {
        if (barrier_seen_[ch]) {
            continue;
        }
        auto captured = inputs_[ch].captureRecordsBeforeBarrier(cid);
        persisted += captured.size();
        snap.inflight_input_buffers[ch] = std::move(captured);
        // Mark trailing barrier as overtaken so we do not re-trigger on it when dequeued.
        if (inputs_[ch].removeBarrier(cid)) {
            overtaken_barriers_[ch] = false;
        } else {
            overtaken_barriers_[ch] = true;
        }
    }

    for (const auto& out_rec : output_buffer_) {
        snap.inflight_output_buffer.push_back(out_rec);
        ++persisted;
    }
    snap.inflight_persisted = persisted;

    completed_snapshots_.push_back(std::move(snap));
    emitted_barriers_.push_back(cid);
    resetActiveState();
}

void UnalignedBarrierHandler::resetActiveState()
{
    active_cid_ = 0;
    start_tick_ = 0;
    barriers_received_ = 0;
    using_unaligned_ = false;
    std::fill(barrier_seen_.begin(), barrier_seen_.end(), false);
}

void UnalignedBarrierHandler::drainAll(int64_t tick)
{
    bool progress = true;
    while (progress) {
        progress = false;
        for (std::size_t ch = 0; ch < num_channels_; ++ch) {
            if (pollChannel(ch, tick)) {
                progress = true;
            }
        }
    }
}

void UnalignedBarrierHandler::restoreFromSnapshot(const UnalignedSnapshot& snap)
{
    operator_state_ = snap.operator_state;
    emitted_outputs_.clear();
    output_buffer_.clear();
    for (std::size_t ch = 0; ch < num_channels_; ++ch) {
        while (!inputs_[ch].empty()) {
            (void)inputs_[ch].pop();
        }
        overtaken_barriers_[ch] = false;
    }
    resetActiveState();

    // Replay persisted output buffer and persisted in-flight input buffers.
    for (const auto& rec : snap.inflight_output_buffer) {
        emitted_outputs_.push_back(rec);
    }
    for (std::size_t ch = 0; ch < snap.inflight_input_buffers.size() && ch < num_channels_; ++ch) {
        for (const auto& rec : snap.inflight_input_buffers[ch]) {
            inputs_[ch].push(ChannelItem::makeRecord(rec.seq, rec.key, rec.value));
        }
    }
}

int64_t UnalignedBarrierHandler::stateValue(const std::string& key) const
{
    const auto it = operator_state_.find(key);
    return (it == operator_state_.end()) ? 0 : it->second;
}

const std::vector<ChannelRecord>& UnalignedBarrierHandler::emittedOutputs() const
{
    return emitted_outputs_;
}

const std::vector<UnalignedSnapshot>& UnalignedBarrierHandler::completedSnapshots() const
{
    return completed_snapshots_;
}

const std::vector<int64_t>& UnalignedBarrierHandler::emittedBarriers() const
{
    return emitted_barriers_;
}
