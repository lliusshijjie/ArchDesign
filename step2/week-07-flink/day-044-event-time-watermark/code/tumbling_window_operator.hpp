#pragma once

#include "watermark_types.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

class TumblingEventTimeWindowOperator {
public:
    TumblingEventTimeWindowOperator(int64_t window_size_ms, int64_t allowed_lateness_ms = 0);

    std::vector<WindowEmission> processEvent(const StreamEvent& event);
    std::vector<WindowEmission> advanceWatermark(int64_t watermark_ms);

    int64_t currentWatermark() const;
    std::size_t activeWindowCount() const;
    const std::vector<LateDroppedEvent>& sideOutput() const;

private:
    struct PaneKey {
        std::string key;
        int64_t start_ms = 0;

        bool operator<(const PaneKey& other) const
        {
            if (start_ms != other.start_ms) {
                return start_ms < other.start_ms;
            }
            return key < other.key;
        }
    };

    int64_t windowStartFor(int64_t ts_ms) const;

    int64_t window_size_ms_ = 1000;
    int64_t allowed_lateness_ms_ = 0;
    int64_t current_watermark_ = INT64_MIN;
    std::map<PaneKey, WindowPane> panes_;
    std::vector<LateDroppedEvent> side_output_;
};
