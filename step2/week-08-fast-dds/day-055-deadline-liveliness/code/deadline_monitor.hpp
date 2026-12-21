#pragma once

#include "status_types.hpp"

#include <cstdint>

class DeadlineMonitor {
public:
    explicit DeadlineMonitor(int64_t period_ms, int64_t start_ms = 0);

    void onSample(int64_t now_ms);
    DeadlineStatus advanceTo(int64_t now_ms);
    DeadlineStatus status() const;

private:
    int64_t period_ms_ = 100;
    int64_t last_reset_ms_ = 0;
    DeadlineStatus status_;
};
