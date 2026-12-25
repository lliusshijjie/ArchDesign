// common.hpp
//
// HikariCP 风格连接池的最小类型：PoolEntry 状态、配置、指标与泄漏报告。

#pragma once

#include <cstdint>

namespace archdesign {

using ConnId = std::uint64_t;
using WorkerId = int;
using Ms = std::int64_t;

enum class EntryState {
    NotInUse,
    InUse,
    Removed
};

struct PoolConfig {
    std::size_t min_idle = 2;
    std::size_t max_size = 5;
    Ms alive_bypass_window_ms = 500;
    Ms idle_timeout_ms = 10'000;
    Ms max_lifetime_ms = 60'000;
    Ms leak_detection_threshold_ms = 2'000;
};

struct PoolMetrics {
    std::uint64_t tl_hits = 0;
    std::uint64_t shared_hits = 0;
    std::uint64_t handoff_hits = 0;
    std::uint64_t created = 0;
    std::uint64_t evicted = 0;
    std::uint64_t validation_runs = 0;
    std::uint64_t validation_skipped = 0;
    std::uint64_t timeouts = 0;
    std::uint64_t leak_warnings = 0;
};

struct LeakReport {
    ConnId conn_id = 0;
    WorkerId worker_id = -1;
    Ms held_ms = 0;
};

struct PoolEntry {
    ConnId id = 0;
    EntryState state = EntryState::NotInUse;
    Ms created_at_ms = 0;
    Ms last_used_at_ms = 0;
    Ms borrowed_at_ms = 0;
    WorkerId borrowed_by = -1;
    bool alive = true;
    bool evict_on_return = false;
    bool leak_reported = false;
    std::uint64_t use_count = 0;
};

}  // namespace archdesign
