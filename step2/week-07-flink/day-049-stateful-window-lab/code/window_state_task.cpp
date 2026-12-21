#include "window_state_task.hpp"

#include <algorithm>
#include <stdexcept>

WindowStateTask::WindowStateTask(std::size_t num_channels,
                                 int64_t window_size_ms,
                                 int64_t out_of_orderness_ms,
                                 int64_t allowed_lateness_ms)
    : num_channels_(num_channels),
      window_size_ms_(window_size_ms),
      out_of_orderness_ms_(out_of_orderness_ms),
      allowed_lateness_ms_(allowed_lateness_ms),
      channel_max_ts_(num_channels, INT64_MIN),
      channel_watermarks_(num_channels, INT64_MIN)
{
    if (num_channels == 0 || window_size_ms <= 0 || out_of_orderness_ms < 0 ||
        allowed_lateness_ms < 0) {
        throw std::invalid_argument("invalid window task configuration");
    }
}

int64_t WindowStateTask::windowStartFor(int64_t ts_ms) const
{
    const int64_t rem = ts_ms % window_size_ms_;
    const int64_t base = ts_ms - rem;
    return (rem < 0) ? (base - window_size_ms_) : base;
}

int64_t WindowStateTask::recomputeWatermark()
{
    int64_t min_wm = INT64_MAX;
    for (int64_t wm : channel_watermarks_) {
        min_wm = std::min(min_wm, wm);
    }
    if (min_wm > combined_watermark_) {
        combined_watermark_ = min_wm;
    }
    return combined_watermark_;
}

std::vector<WindowOutput> WindowStateTask::fireEligibleWindows()
{
    std::vector<WindowOutput> emissions;
    for (auto it = panes_.begin(); it != panes_.end();) {
        WindowPaneState& pane = it->second;
        const int64_t max_ts = pane.end_ms - 1;
        if (!pane.fired && combined_watermark_ >= max_ts) {
            pane.fired = true;
            emissions.push_back(
                WindowOutput{pane.key, pane.start_ms, pane.end_ms, pane.sum, pane.count, false});
        }
        if (combined_watermark_ >= max_ts + allowed_lateness_ms_) {
            it = panes_.erase(it);
        } else {
            ++it;
        }
    }
    return emissions;
}

std::vector<WindowOutput> WindowStateTask::processEvent(const LabEvent& event)
{
    if (event.partition >= num_channels_) {
        throw std::out_of_range("partition index out of range");
    }
    std::vector<WindowOutput> emissions;
    const int64_t start_ms = windowStartFor(event.event_time_ms);
    const int64_t end_ms = start_ms + window_size_ms_;
    const int64_t purge_boundary = end_ms - 1 + allowed_lateness_ms_;

    if (combined_watermark_ >= purge_boundary) {
        side_output_.push_back(event);
    } else {
        const PaneKey pk{event.key, start_ms};
        WindowPaneState& pane = panes_[pk];
        if (pane.count == 0) {
            pane.key = event.key;
            pane.start_ms = start_ms;
            pane.end_ms = end_ms;
        }
        pane.sum += event.value;
        pane.count += 1;
        if (pane.fired) {
            emissions.push_back(
                WindowOutput{pane.key, pane.start_ms, pane.end_ms, pane.sum, pane.count, true});
        }
    }

    if (event.event_time_ms > channel_max_ts_[event.partition]) {
        channel_max_ts_[event.partition] = event.event_time_ms;
        const int64_t cand = event.event_time_ms - out_of_orderness_ms_ - 1;
        if (cand > channel_watermarks_[event.partition]) {
            channel_watermarks_[event.partition] = cand;
        }
    }
    recomputeWatermark();
    auto fired = fireEligibleWindows();
    emissions.insert(emissions.end(), fired.begin(), fired.end());
    return emissions;
}

std::vector<WindowOutput> WindowStateTask::flushEndOfStream()
{
    int64_t max_end = combined_watermark_;
    for (const auto& [pk, pane] : panes_) {
        (void)pk;
        max_end = std::max(max_end, pane.end_ms + allowed_lateness_ms_ + 1);
    }
    if (max_end > combined_watermark_) {
        combined_watermark_ = max_end;
    }
    return fireEligibleWindows();
}

TaskStateSnapshot WindowStateTask::snapshot(const std::vector<LabEvent>& inflight_records) const
{
    return TaskStateSnapshot{
        channel_watermarks_, combined_watermark_, panes_, side_output_, inflight_records};
}

void WindowStateTask::restore(const TaskStateSnapshot& snap)
{
    channel_watermarks_ = snap.channel_watermarks;
    channel_max_ts_.assign(num_channels_, INT64_MIN);
    for (std::size_t i = 0; i < num_channels_ && i < channel_watermarks_.size(); ++i) {
        if (channel_watermarks_[i] != INT64_MIN) {
            channel_max_ts_[i] = channel_watermarks_[i] + out_of_orderness_ms_ + 1;
        }
    }
    combined_watermark_ = snap.combined_watermark;
    panes_ = snap.panes;
    side_output_ = snap.side_output;
}

std::size_t WindowStateTask::sideOutputCount() const
{
    return side_output_.size();
}

int64_t WindowStateTask::combinedWatermark() const
{
    return combined_watermark_;
}
