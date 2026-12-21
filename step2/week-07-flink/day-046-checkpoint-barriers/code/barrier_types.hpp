#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

enum class ItemKind {
    Record,
    Barrier
};

struct StreamItem {
    ItemKind kind = ItemKind::Record;
    std::size_t channel = 0;
    std::string key;
    int64_t value = 0;
    int64_t checkpoint_id = 0;
    int64_t arrival_tick = 0;

    static StreamItem record(std::size_t ch, const std::string& k, int64_t v, int64_t tick)
    {
        return StreamItem{ItemKind::Record, ch, k, v, 0, tick};
    }

    static StreamItem barrier(std::size_t ch, int64_t cid, int64_t tick)
    {
        return StreamItem{ItemKind::Barrier, ch, "", 0, cid, tick};
    }
};

struct ChannelStats {
    bool blocked = false;
    std::size_t buffered_count = 0;
};

struct OperatorStateSnapshot {
    int64_t checkpoint_id = 0;
    std::map<std::string, int64_t> sums;
    int64_t alignment_ticks = 0;
    std::size_t buffered_records = 0;
};

struct CheckpointAck {
    int64_t checkpoint_id = 0;
    bool aborted = false;
    OperatorStateSnapshot snapshot;
};
