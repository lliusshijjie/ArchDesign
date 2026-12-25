// common.hpp
//
// Go GMP 调度模型的最小类型定义：G/P/M 状态、配置与指标。

#pragma once

#include <cstdint>

namespace archdesign {

using GId = std::int64_t;
using PId = int;
using MId = int;
using Tick = std::int64_t;

enum class GState {
    Runnable,
    Running,
    Waiting,
    Dead
};

enum class PStatus {
    Idle,
    Running,
    Syscall
};

enum class WaitReason {
    None,
    Syscall,
    Netpoll
};

struct Goroutine {
    GId id = 0;
    GState state = GState::Runnable;
    WaitReason wait_reason = WaitReason::None;
    int remaining_work = 1;
    int executed_work = 0;
    int slice_ticks = 0;
    int total_run_ticks = 0;
    int syscall_remaining = 0;
    Tick io_ready_tick = 0;
    bool preempt_flag = false;
    int preempt_count = 0;

    // 可选事件注入：在 executed_work 到达指定值时触发一次阻塞 syscall 或 netpoll I/O。
    int syscall_at_work = -1;
    int syscall_duration = 0;
    bool syscall_done = false;
    int io_wait_at_work = -1;
    int io_wait_duration = 0;
    bool io_wait_done = false;

    MId blocked_m = -1;
    PId last_p = -1;
    Tick finish_tick = -1;
};

struct SchedulerConfig {
    int num_p = 4;
    std::size_t local_q_cap = 256;
    int global_check_interval = 61;
    int preempt_slice_ticks = 10;
    int syscall_retake_ticks = 1;
    int max_spinning_ratio = 2;  // max spinning M = max(1, num_p / max_spinning_ratio)
};

struct SchedulerMetrics {
    std::uint64_t completed = 0;
    std::uint64_t steals = 0;
    std::uint64_t preemptions = 0;
    std::uint64_t handoffs = 0;
    std::uint64_t global_checks = 0;
    std::uint64_t netpoll_wakes = 0;
    std::uint64_t overflow_spills = 0;
    int max_m_created = 0;
    int max_spinning_observed = 0;
};

}  // namespace archdesign
