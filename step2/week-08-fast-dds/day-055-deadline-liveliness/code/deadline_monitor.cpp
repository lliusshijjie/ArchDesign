#include "deadline_monitor.hpp"

#include <stdexcept>

DeadlineMonitor::DeadlineMonitor(int64_t period_ms, int64_t start_ms)
    : period_ms_(period_ms), last_reset_ms_(start_ms)
{
    if (period_ms_ <= 0) {
        throw std::invalid_argument("deadline period_ms must be positive");
    }
}

void DeadlineMonitor::onSample(int64_t now_ms)
{
    if (now_ms >= last_reset_ms_) {
        last_reset_ms_ = now_ms;
    }
}

DeadlineStatus DeadlineMonitor::advanceTo(int64_t now_ms)
{
    if (now_ms < last_reset_ms_ + period_ms_) {
        status_.total_count_change = 0;
        return status_;
    }
    const int64_t missed = (now_ms - last_reset_ms_) / period_ms_;
    last_reset_ms_ += missed * period_ms_;
    status_.total_count += missed;
    status_.total_count_change = missed;
    return status_;
}

DeadlineStatus DeadlineMonitor::status() const
{
    return status_;
}
