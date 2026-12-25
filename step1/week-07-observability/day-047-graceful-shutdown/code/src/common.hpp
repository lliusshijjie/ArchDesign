// common.hpp
//
// 优雅关闭（SIGTERM -> PreStopWait -> Draining -> Stopped）的最小类型。

#pragma once

#include <cstdint>

namespace archdesign {

using Ms = std::int64_t;
using ConnId = std::uint64_t;
using ReqId = std::uint64_t;

enum class LifecycleState {
    Starting,
    Running,
    PreStopWait,
    Draining,
    Stopped
};

struct ShutdownConfig {
    Ms pre_stop_delay_ms = 1000;
    Ms drain_timeout_ms = 5000;
};

enum class AcceptStatus {
    Accepted,
    RejectedNotReady,
    RejectedDraining
};

struct AcceptResult {
    AcceptStatus status = AcceptStatus::Accepted;
    ReqId req_id = 0;
    bool send_connection_close = false;
};

struct ShutdownMetrics {
    std::uint64_t accepted_requests = 0;
    std::uint64_t rejected_draining = 0;
    std::uint64_t completed_requests = 0;
    std::uint64_t aborted_requests = 0;
    std::uint64_t idle_conns_closed = 0;
    std::uint64_t hooks_executed = 0;
    std::uint64_t hooks_failed = 0;
};

}  // namespace archdesign
