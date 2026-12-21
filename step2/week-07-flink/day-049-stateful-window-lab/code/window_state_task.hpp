#pragma once

#include "lab_types.hpp"

#include <cstdint>
#include <map>
#include <vector>

class WindowStateTask {
public:
    WindowStateTask(std::size_t num_channels,
                    int64_t window_size_ms,
                    int64_t out_of_orderness_ms,
                    int64_t allowed_lateness_ms);

    std::vector<WindowOutput> processEvent(const LabEvent& event);
    std::vector<WindowOutput> flushEndOfStream();

    TaskStateSnapshot snapshot(const std::vector<LabEvent>& inflight_records = {}) const;
    void restore(const TaskStateSnapshot& snap);

    std::size_t sideOutputCount() const;
    int64_t combinedWatermark() const;

private:
    int64_t windowStartFor(int64_t ts_ms) const;
    int64_t recomputeWatermark();
    std::vector<WindowOutput> fireEligibleWindows();

    std::size_t num_channels_ = 0;
    int64_t window_size_ms_ = 1000;
    int64_t out_of_orderness_ms_ = 0;
    int64_t allowed_lateness_ms_ = 0;

    std::vector<int64_t> channel_max_ts_;
    std::vector<int64_t> channel_watermarks_;
    int64_t combined_watermark_ = INT64_MIN;
    std::map<PaneKey, WindowPaneState> panes_;
    std::vector<LabEvent> side_output_;
};
