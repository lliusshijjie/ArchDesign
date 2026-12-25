#include "shutdown_coordinator.hpp"

#include <utility>

namespace archdesign {

ShutdownCoordinator::ShutdownCoordinator(ShutdownConfig config) : config_(config) {}

void ShutdownCoordinator::mark_ready() {
    if (state_ == LifecycleState::Starting) {
        state_ = LifecycleState::Running;
    }
}

bool ShutdownCoordinator::liveness_ok() const { return state_ != LifecycleState::Stopped; }

bool ShutdownCoordinator::readiness_ok() const { return state_ == LifecycleState::Running; }

LifecycleState ShutdownCoordinator::state() const { return state_; }

void ShutdownCoordinator::register_hook(std::string name, std::function<void()> fn) {
    hooks_.push_back(Hook{std::move(name), std::move(fn)});
}

ConnId ShutdownCoordinator::open_connection(bool keep_alive) {
    return drainer_.open_connection(keep_alive);
}

AcceptResult ShutdownCoordinator::accept_request(ConnId conn_id, Ms now_ms) {
    if (state_ == LifecycleState::Starting) {
        return AcceptResult{AcceptStatus::RejectedNotReady, 0, true};
    }
    if (state_ == LifecycleState::Draining || state_ == LifecycleState::Stopped) {
        ++metrics_.rejected_draining;
        return AcceptResult{AcceptStatus::RejectedDraining, 0, true};
    }

    const ReqId rid = drainer_.start_request(conn_id, now_ms);
    if (rid == 0) {
        ++metrics_.rejected_draining;
        return AcceptResult{AcceptStatus::RejectedDraining, 0, true};
    }
    ++metrics_.accepted_requests;
    const bool send_close = (state_ == LifecycleState::PreStopWait);
    return AcceptResult{AcceptStatus::Accepted, rid, send_close};
}

bool ShutdownCoordinator::complete_request(ReqId req_id, Ms now_ms) {
    (void)now_ms;
    const bool drain_active =
        (state_ == LifecycleState::PreStopWait || state_ == LifecycleState::Draining);
    if (!drainer_.finish_request(req_id, drain_active)) return false;
    ++metrics_.completed_requests;

    // 所有在途请求排空后立即完成退出，不空等到 drain_timeout_ms。
    if (state_ == LifecycleState::Draining && drainer_.in_flight_count() == 0) {
        finish_stopped();
    }
    return true;
}

void ShutdownCoordinator::begin_shutdown(Ms now_ms) {
    if (state_ == LifecycleState::PreStopWait || state_ == LifecycleState::Draining ||
        state_ == LifecycleState::Stopped) {
        return;  // 幂等忽略重复 SIGTERM
    }
    if (config_.pre_stop_delay_ms > 0) {
        state_ = LifecycleState::PreStopWait;
        pre_stop_until_ms_ = now_ms + config_.pre_stop_delay_ms;
        return;
    }
    enter_draining(now_ms);
}

void ShutdownCoordinator::advance_time(Ms now_ms) {
    if (state_ == LifecycleState::PreStopWait && now_ms >= pre_stop_until_ms_) {
        enter_draining(now_ms);
    }
    if (state_ == LifecycleState::Draining) {
        if (drainer_.in_flight_count() == 0 || now_ms >= drain_deadline_ms_) {
            finish_stopped();
        }
    }
}

void ShutdownCoordinator::enter_draining(Ms now_ms) {
    state_ = LifecycleState::Draining;
    drain_deadline_ms_ = now_ms + config_.drain_timeout_ms;
    metrics_.idle_conns_closed += drainer_.close_idle_connections();
    if (drainer_.in_flight_count() == 0) {
        finish_stopped();
    }
}

void ShutdownCoordinator::finish_stopped() {
    if (state_ == LifecycleState::Stopped) return;
    metrics_.aborted_requests += drainer_.abort_remaining();
    state_ = LifecycleState::Stopped;

    if (!hooks_ran_) {
        hooks_ran_ = true;
        // LIFO 顺序执行清理钩子，单个钩子异常不阻断其余资源释放。
        for (auto it = hooks_.rbegin(); it != hooks_.rend(); ++it) {
            try {
                if (it->fn) it->fn();
                ++metrics_.hooks_executed;
            } catch (...) {
                ++metrics_.hooks_failed;
            }
        }
    }
}

const ShutdownMetrics& ShutdownCoordinator::metrics() const { return metrics_; }
const ConnectionDrainer& ShutdownCoordinator::drainer() const { return drainer_; }

}  // namespace archdesign
