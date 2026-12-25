// common.hpp
//
// Tokio 风格异步运行时最小类型：TaskId、PollStatus、IoToken 与指标。

#pragma once

#include <cstdint>

namespace archdesign {

using TaskId = std::uint64_t;
using Ms = std::int64_t;
using IoToken = std::uint64_t;

enum class PollStatus {
    Pending,
    Ready,
    Cancelled
};

struct RuntimeMetrics {
    std::uint64_t polls = 0;
    std::uint64_t wakes = 0;
    std::uint64_t coop_yields = 0;
    std::uint64_t timers_fired = 0;
    std::uint64_t io_wakes = 0;
    std::uint64_t blocking_completed = 0;
    std::uint64_t completed = 0;
    std::uint64_t cancelled = 0;
};

}  // namespace archdesign
