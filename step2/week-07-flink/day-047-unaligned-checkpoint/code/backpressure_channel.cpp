#include "backpressure_channel.hpp"

#include <stdexcept>

BackpressureChannel::BackpressureChannel(std::size_t capacity)
    : capacity_(capacity)
{
    if (capacity_ == 0) {
        throw std::invalid_argument("channel capacity must be positive");
    }
}

void BackpressureChannel::push(const ChannelItem& item)
{
    if (queue_.size() >= capacity_) {
        throw std::overflow_error("backpressure channel overflow");
    }
    queue_.push_back(item);
}

bool BackpressureChannel::empty() const
{
    return queue_.empty();
}

std::size_t BackpressureChannel::size() const
{
    return queue_.size();
}

const ChannelItem& BackpressureChannel::front() const
{
    if (queue_.empty()) {
        throw std::underflow_error("backpressure channel is empty");
    }
    return queue_.front();
}

ChannelItem BackpressureChannel::pop()
{
    if (queue_.empty()) {
        throw std::underflow_error("backpressure channel is empty");
    }
    ChannelItem item = std::move(queue_.front());
    queue_.pop_front();
    return item;
}

std::vector<ChannelRecord> BackpressureChannel::captureRecordsBeforeBarrier(int64_t checkpoint_id)
{
    std::vector<ChannelRecord> captured;
    for (const auto& item : queue_) {
        if (item.is_barrier && item.checkpoint_id == checkpoint_id) {
            break;
        }
        if (!item.is_barrier) {
            captured.push_back(item.record);
        }
    }
    return captured;
}

bool BackpressureChannel::removeBarrier(int64_t checkpoint_id)
{
    for (auto it = queue_.begin(); it != queue_.end(); ++it) {
        if (it->is_barrier && it->checkpoint_id == checkpoint_id) {
            queue_.erase(it);
            return true;
        }
    }
    return false;
}
