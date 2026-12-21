#pragma once

#include <cstdint>
#include <vector>

class BoundedOutOfOrdernessGenerator {
public:
    explicit BoundedOutOfOrdernessGenerator(int64_t max_out_of_orderness_ms);

    void onEvent(int64_t event_timestamp_ms);
    int64_t currentWatermark() const;

private:
    int64_t max_out_of_orderness_ms_ = 0;
    int64_t max_seen_ts_ = INT64_MIN;
    int64_t emitted_watermark_ = INT64_MIN;
    bool seen_any_ = false;
};

class MultiInputWatermarkTracker {
public:
    explicit MultiInputWatermarkTracker(std::size_t num_channels);

    int64_t updateChannel(std::size_t channel, int64_t watermark_ms);
    int64_t markIdle(std::size_t channel, bool idle);
    int64_t combinedWatermark() const;

private:
    struct ChannelState {
        int64_t watermark_ms = INT64_MIN;
        bool idle = false;
    };

    int64_t recompute();

    std::vector<ChannelState> channels_;
    int64_t combined_watermark_ = INT64_MIN;
};
