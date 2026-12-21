#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

enum class CheckpointMode {
    Aligned,
    Unaligned,
    AlternatingWithTimeout
};

struct ChannelRecord {
    int64_t seq = 0;
    std::string key;
    int64_t value = 0;
};

struct ChannelItem {
    bool is_barrier = false;
    int64_t checkpoint_id = 0;
    ChannelRecord record;

    static ChannelItem makeRecord(int64_t seq, const std::string& key, int64_t value)
    {
        return ChannelItem{false, 0, ChannelRecord{seq, key, value}};
    }

    static ChannelItem makeBarrier(int64_t cid)
    {
        return ChannelItem{true, cid, ChannelRecord{}};
    }
};

struct UnalignedSnapshot {
    int64_t checkpoint_id = 0;
    std::map<std::string, int64_t> operator_state;
    std::vector<std::vector<ChannelRecord>> inflight_input_buffers;
    std::vector<ChannelRecord> inflight_output_buffer;
    int64_t alignment_ticks = 0;
    std::size_t inflight_persisted = 0;
    bool switched_to_unaligned = false;
};

struct CheckpointMetrics {
    int64_t alignment_ticks = 0;
    std::size_t inflight_persisted = 0;
    bool switched_to_unaligned = false;
};
