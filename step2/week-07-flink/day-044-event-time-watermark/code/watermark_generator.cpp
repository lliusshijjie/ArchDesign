#include "watermark_generator.hpp"

#include <algorithm>
#include <stdexcept>

BoundedOutOfOrdernessGenerator::BoundedOutOfOrdernessGenerator(int64_t max_out_of_orderness_ms)
    : max_out_of_orderness_ms_(max_out_of_orderness_ms)
{
    if (max_out_of_orderness_ms_ < 0) {
        throw std::invalid_argument("max_out_of_orderness_ms must be non-negative");
    }
}

void BoundedOutOfOrdernessGenerator::onEvent(int64_t event_timestamp_ms)
{
    if (!seen_any_ || event_timestamp_ms > max_seen_ts_) {
        max_seen_ts_ = event_timestamp_ms;
        seen_any_ = true;
    }
    const int64_t candidate = max_seen_ts_ - max_out_of_orderness_ms_ - 1;
    if (candidate > emitted_watermark_) {
        emitted_watermark_ = candidate;
    }
}

int64_t BoundedOutOfOrdernessGenerator::currentWatermark() const
{
    return emitted_watermark_;
}

MultiInputWatermarkTracker::MultiInputWatermarkTracker(std::size_t num_channels)
    : channels_(num_channels)
{
    if (num_channels == 0) {
        throw std::invalid_argument("num_channels must be positive");
    }
}

int64_t MultiInputWatermarkTracker::updateChannel(std::size_t channel, int64_t watermark_ms)
{
    if (channel >= channels_.size()) {
        throw std::out_of_range("channel out of range");
    }
    channels_[channel].idle = false;
    if (watermark_ms > channels_[channel].watermark_ms) {
        channels_[channel].watermark_ms = watermark_ms;
    }
    return recompute();
}

int64_t MultiInputWatermarkTracker::markIdle(std::size_t channel, bool idle)
{
    if (channel >= channels_.size()) {
        throw std::out_of_range("channel out of range");
    }
    channels_[channel].idle = idle;
    return recompute();
}

int64_t MultiInputWatermarkTracker::combinedWatermark() const
{
    return combined_watermark_;
}

int64_t MultiInputWatermarkTracker::recompute()
{
    bool has_active = false;
    int64_t min_wm = INT64_MAX;
    for (const auto& ch : channels_) {
        if (ch.idle) {
            continue;
        }
        has_active = true;
        min_wm = std::min(min_wm, ch.watermark_ms);
    }
    if (has_active && min_wm > combined_watermark_) {
        combined_watermark_ = min_wm;
    }
    return combined_watermark_;
}
