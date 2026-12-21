#include "tumbling_window_operator.hpp"

#include <stdexcept>

TumblingEventTimeWindowOperator::TumblingEventTimeWindowOperator(int64_t window_size_ms,
                                                                 int64_t allowed_lateness_ms)
    : window_size_ms_(window_size_ms), allowed_lateness_ms_(allowed_lateness_ms)
{
    if (window_size_ms_ <= 0) {
        throw std::invalid_argument("window_size_ms must be positive");
    }
    if (allowed_lateness_ms_ < 0) {
        throw std::invalid_argument("allowed_lateness_ms must be non-negative");
    }
}

int64_t TumblingEventTimeWindowOperator::windowStartFor(int64_t ts_ms) const
{
    const int64_t rem = ts_ms % window_size_ms_;
    const int64_t base = ts_ms - rem;
    return (rem < 0) ? (base - window_size_ms_) : base;
}

std::vector<WindowEmission> TumblingEventTimeWindowOperator::processEvent(const StreamEvent& event)
{
    std::vector<WindowEmission> emissions;
    const int64_t start_ms = windowStartFor(event.timestamp_ms);
    const int64_t end_ms = start_ms + window_size_ms_;
    const int64_t purge_boundary = end_ms - 1 + allowed_lateness_ms_;

    if (current_watermark_ >= purge_boundary) {
        side_output_.push_back(LateDroppedEvent{event, current_watermark_});
        return emissions;
    }

    const PaneKey pk{event.key, start_ms};
    WindowPane& pane = panes_[pk];
    if (pane.count == 0) {
        pane.key = event.key;
        pane.start_ms = start_ms;
        pane.end_ms = end_ms;
    }
    pane.sum += event.value;
    pane.count += 1;

    // Late event arriving after initial fire but within allowed lateness triggers an update.
    if (pane.fired) {
        emissions.push_back(WindowEmission{
            pane.key, pane.start_ms, pane.end_ms, pane.sum, pane.count, true});
    }
    return emissions;
}

std::vector<WindowEmission> TumblingEventTimeWindowOperator::advanceWatermark(int64_t watermark_ms)
{
    std::vector<WindowEmission> emissions;
    if (watermark_ms <= current_watermark_) {
        return emissions;
    }
    current_watermark_ = watermark_ms;

    for (auto it = panes_.begin(); it != panes_.end();) {
        WindowPane& pane = it->second;
        const int64_t max_ts = pane.end_ms - 1;
        if (!pane.fired && current_watermark_ >= max_ts) {
            pane.fired = true;
            emissions.push_back(WindowEmission{
                pane.key, pane.start_ms, pane.end_ms, pane.sum, pane.count, false});
        }
        const int64_t purge_boundary = max_ts + allowed_lateness_ms_;
        if (current_watermark_ >= purge_boundary) {
            it = panes_.erase(it);
        } else {
            ++it;
        }
    }
    return emissions;
}

int64_t TumblingEventTimeWindowOperator::currentWatermark() const
{
    return current_watermark_;
}

std::size_t TumblingEventTimeWindowOperator::activeWindowCount() const
{
    return panes_.size();
}

const std::vector<LateDroppedEvent>& TumblingEventTimeWindowOperator::sideOutput() const
{
    return side_output_;
}
