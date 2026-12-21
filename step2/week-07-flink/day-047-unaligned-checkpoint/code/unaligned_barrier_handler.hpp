#pragma once

#include "backpressure_channel.hpp"
#include "unaligned_types.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

class UnalignedBarrierHandler {
public:
    UnalignedBarrierHandler(std::size_t num_channels,
                            CheckpointMode mode,
                            int64_t aligned_timeout_ticks = 0);

    void enqueueInput(std::size_t channel, const ChannelItem& item);
    void enqueuePendingOutput(const ChannelRecord& rec);

    // Poll one step from a specific channel at the given tick.
    bool pollChannel(std::size_t channel, int64_t tick);

    // Advance timeout check even if no new items arrive on the slow channel.
    void checkTimeout(int64_t tick);

    // Drain remaining post-checkpoint records across all channels.
    void drainAll(int64_t tick);

    void restoreFromSnapshot(const UnalignedSnapshot& snap);

    int64_t stateValue(const std::string& key) const;
    const std::vector<ChannelRecord>& emittedOutputs() const;
    const std::vector<UnalignedSnapshot>& completedSnapshots() const;
    const std::vector<int64_t>& emittedBarriers() const;

private:
    void applyRecord(const ChannelRecord& rec);
    void finalizeAlignedSnapshot(int64_t cid, int64_t end_tick);
    void finalizeUnalignedSnapshot(int64_t cid, int64_t end_tick, bool switched);
    void resetActiveState();

    std::size_t num_channels_ = 0;
    CheckpointMode mode_ = CheckpointMode::Aligned;
    int64_t aligned_timeout_ticks_ = 0;

    std::vector<BackpressureChannel> inputs_;
    std::vector<bool> barrier_seen_;
    std::vector<bool> overtaken_barriers_;
    std::deque<ChannelRecord> output_buffer_;

    std::map<std::string, int64_t> operator_state_;
    std::vector<ChannelRecord> emitted_outputs_;
    std::vector<UnalignedSnapshot> completed_snapshots_;
    std::vector<int64_t> emitted_barriers_;

    int64_t active_cid_ = 0;
    int64_t start_tick_ = 0;
    std::size_t barriers_received_ = 0;
    bool using_unaligned_ = false;
};
