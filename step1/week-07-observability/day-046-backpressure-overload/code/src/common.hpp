// common.hpp
//
// 背压与过载保护的最小类型。

#pragma once

#include <cstdint>

namespace archdesign {

using Ms = std::int64_t;

enum class Priority {
    BestEffort = 0,
    Normal = 1,
    Critical = 2
};

enum class DropPolicy {
    DropTail,
    DropHead,
    PriorityShed
};

struct QueueItem {
    std::uint64_t id = 0;
    Priority priority = Priority::Normal;
    Ms enqueued_ms = 0;
    Ms deadline_ms = 0;  // 0 表示不过期
};

struct CoDelConfig {
    Ms target_delay_ms = 20;
    Ms interval_ms = 100;
};

struct VegasConfig {
    double initial_limit = 10.0;
    double min_limit = 2.0;
    double max_limit = 100.0;
    double alpha = 3.0;
    double beta = 6.0;
};

struct GradientConfig {
    double initial_limit = 10.0;
    double min_limit = 2.0;
    double max_limit = 100.0;
    double queue_allowance = 2.0;
    double smoothing = 0.2;
};

}  // namespace archdesign
