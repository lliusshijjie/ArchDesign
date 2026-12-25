#include "service.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

ObservableService::ObservableService(ServiceConfig cfg)
    : cfg_(std::move(cfg)),
      telemetry_(cfg_.service_name, cfg_.tail_slow_threshold_ms, cfg_.keep_logs),
      admission_(cfg_) {}

void ObservableService::register_route(const std::string& path, Handler handler) {
    routes_[path] = std::move(handler);
}

void ObservableService::add_plugin(PluginEntry plugin) {
    plugins_.push_back(std::move(plugin));
    std::stable_sort(plugins_.begin(), plugins_.end(), [](const PluginEntry& a, const PluginEntry& b) {
        return a.priority < b.priority;
    });
}

void ObservableService::register_shutdown_hook(std::string name, std::function<void()> fn) {
    hooks_.emplace_back(std::move(name), std::move(fn));
}

void ObservableService::start() {
    if (state_ == ServiceState::Starting) state_ = ServiceState::Running;
}

void ObservableService::begin_shutdown(Ms now_ms) {
    if (state_ == ServiceState::PreStopWait || state_ == ServiceState::Draining ||
        state_ == ServiceState::Stopped) {
        return;
    }
    if (cfg_.pre_stop_delay_ms > 0) {
        state_ = ServiceState::PreStopWait;
        pre_stop_until_ms_ = now_ms + cfg_.pre_stop_delay_ms;
    } else {
        enter_draining(now_ms);
    }
}

void ObservableService::advance_time(Ms now_ms) {
    if (state_ == ServiceState::PreStopWait && now_ms >= pre_stop_until_ms_) {
        enter_draining(now_ms);
    }
    if (state_ == ServiceState::Draining) {
        if (admission_.in_flight() == 0 || now_ms >= drain_deadline_ms_) {
            finish_stopped();
        }
    }
}

void ObservableService::enter_draining(Ms now_ms) {
    state_ = ServiceState::Draining;
    drain_deadline_ms_ = now_ms + cfg_.drain_timeout_ms;
    if (admission_.in_flight() == 0) finish_stopped();
}

void ObservableService::finish_stopped() {
    if (state_ == ServiceState::Stopped) return;
    aborted_on_shutdown_ = static_cast<std::uint64_t>(admission_.in_flight());
    state_ = ServiceState::Stopped;
    if (!hooks_ran_) {
        hooks_ran_ = true;
        for (auto it = hooks_.rbegin(); it != hooks_.rend(); ++it) {
            try {
                if (it->second) it->second();
                ++hooks_executed_;
            } catch (...) {
                // 单个清理钩子失败不阻断其余资源释放。
            }
        }
    }
}

bool ObservableService::liveness_ok() const { return state_ != ServiceState::Stopped; }
bool ObservableService::readiness_ok() const { return state_ == ServiceState::Running; }
ServiceState ObservableService::state() const { return state_; }

ServiceResponse ObservableService::handle(ServiceRequest req) {
    std::string parent_span_id;
    auto [trace_id, span_id] = telemetry_.extract_or_start_trace(req.headers, parent_span_id);
    const bool matched = routes_.count(req.route) != 0;
    const std::string metric_route = matched ? req.route : "__unmatched__";

    ServiceResponse resp;
    resp.trace_id = trace_id;
    resp.span_id = span_id;
    resp.headers["traceparent"] = "00-" + trace_id + "-" + span_id + "-01";

    if (state_ == ServiceState::Starting || state_ == ServiceState::Draining ||
        state_ == ServiceState::Stopped) {
        resp.status = 503;
        resp.body = "draining";
        resp.headers["Connection"] = "close";
        telemetry_.record_request(metric_route, resp.status, 0, req.now_ms, trace_id, span_id,
                                  parent_span_id, "rejected_lifecycle");
        return resp;
    }

    if (state_ == ServiceState::PreStopWait) {
        resp.headers["Connection"] = "close";
    }

    if (!admission_.try_acquire(req.priority)) {
        resp.status = 429;
        resp.body = "overloaded";
        telemetry_.record_request(metric_route, resp.status, 0, req.now_ms, trace_id, span_id,
                                  parent_span_id, "load_shed");
        return resp;
    }

    // 执行插件链 on_request
    std::vector<PluginEntry*> entered;
    bool stopped = false;
    bool plugin_aborted = false;
    for (auto& p : plugins_) {
        if (!p.on_request) {
            entered.push_back(&p);
            continue;
        }
        try {
            const PluginDecision d = p.on_request(req, resp);
            if (d == PluginDecision::StopIteration) {
                stopped = true;
                break;
            }
            entered.push_back(&p);
        } catch (...) {
            ++plugin_faults_;
            if (p.fail_closed) {
                resp.status = 500;
                resp.body = "plugin_error:" + p.name;
                stopped = true;
                plugin_aborted = true;
                break;
            }
        }
    }

    if (!stopped && !plugin_aborted) {
        if (matched) {
            ServiceResponse hr = routes_.at(req.route)(req);
            resp.status = hr.status;
            resp.body = std::move(hr.body);
            for (const auto& [k, v] : hr.headers) resp.headers[k] = v;
        } else {
            resp.status = 404;
            resp.body = "not_found";
        }
    }

    // 逆序执行已进入插件的 on_response
    for (auto it = entered.rbegin(); it != entered.rend(); ++it) {
        if (!(*it)->on_response) continue;
        try {
            (*it)->on_response(req, resp);
        } catch (...) {
            ++plugin_faults_;
        }
    }

    admission_.release(req.simulated_latency_ms);
    if (state_ == ServiceState::Draining && admission_.in_flight() == 0) {
        finish_stopped();
    }

    telemetry_.record_request(metric_route, resp.status, req.simulated_latency_ms, req.now_ms,
                              trace_id, span_id, parent_span_id, req.body);
    return resp;
}

bool ObservableService::hold_in_flight(Priority priority) {
    return admission_.try_acquire(priority);
}

void ObservableService::release_in_flight(Ms rtt_ms) {
    admission_.release(rtt_ms);
    if (state_ == ServiceState::Draining && admission_.in_flight() == 0) {
        finish_stopped();
    }
}

const TelemetryHub& ObservableService::telemetry() const { return telemetry_; }
const AdmissionController& ObservableService::admission() const { return admission_; }
std::uint64_t ObservableService::plugin_faults() const { return plugin_faults_; }
std::uint64_t ObservableService::aborted_on_shutdown() const { return aborted_on_shutdown_; }
std::uint64_t ObservableService::hooks_executed() const { return hooks_executed_; }

}  // namespace archdesign
