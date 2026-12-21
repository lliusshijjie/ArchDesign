#pragma once

#include "unaligned_types.hpp"

#include <deque>
#include <vector>

class BackpressureChannel {
public:
    explicit BackpressureChannel(std::size_t capacity = 64);

    void push(const ChannelItem& item);
    bool empty() const;
    std::size_t size() const;
    const ChannelItem& front() const;
    ChannelItem pop();

    // Overtake the queue to extract all records preceding the given barrier checkpoint_id.
    std::vector<ChannelRecord> captureRecordsBeforeBarrier(int64_t checkpoint_id);

    // Move queued barrier to the front after records preceding it have been persisted.
    bool removeBarrier(int64_t checkpoint_id);

private:
    std::size_t capacity_ = 64;
    std::deque<ChannelItem> queue_;
};
