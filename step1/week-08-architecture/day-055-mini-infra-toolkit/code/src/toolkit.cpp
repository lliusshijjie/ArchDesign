// toolkit.cpp
//
// Day 55 MiniInfraApp 实现。

#include "toolkit.hpp"

#include <chrono>
#include <utility>

namespace archdesign {

MiniInfraApp::MiniInfraApp(std::string service_name, std::size_t threads, std::size_t max_queue,
                           RejectPolicy policy)
    : service_name_(std::move(service_name)),
      threads_(threads),
      max_queue_(max_queue),
      policy_(policy) {
    config_.watch("log_level", [this](const std::string&, const std::string& val) {
        obs_.set_min_level(parse_log_level(val));
        obs_.log(LogLevel::Info, "log_level reloaded", {{"log_level", val}});
    });
}

MiniInfraApp::~MiniInfraApp() {
    shutdown();
}

void MiniInfraApp::start() {
    if (state_.load() == AppState::Running) {
        return;
    }
    config_.update({{"service", service_name_}, {"log_level", "info"}});
    executor_ = std::make_unique<Executor>(threads_, max_queue_, policy_);
    state_.store(AppState::Running);
    obs_.set_gauge("app_ready", 1.0);
    obs_.log(LogLevel::Info, "app started", {{"service", service_name_}});
}

bool MiniInfraApp::submit_work(const std::string& op_name, std::function<void()> fn) {
    if (state_.load() != AppState::Running || !executor_) {
        obs_.inc_counter("work_rejected_total");
        return false;
    }
    obs_.inc_counter("work_requests_total");
    const bool ok = executor_->submit([this, op_name, task = std::move(fn)]() {
        const auto t0 = std::chrono::steady_clock::now();
        try {
            if (task) task();
            const double ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            obs_.observe_latency_ms("work_latency_ms", ms);
            obs_.inc_counter("work_completed_total");
        } catch (const std::exception& e) {
            obs_.inc_counter("work_errors_total");
            obs_.log(LogLevel::Error, "work failed", {{"op", op_name}, {"error", e.what()}});
        }
    });
    if (!ok) {
        obs_.inc_counter("work_rejected_total");
    }
    return ok;
}

TimerId MiniInfraApp::schedule_periodic(Ms period_ms, std::function<void()> fn) {
    return timers_.schedule_every(period_ms, std::move(fn));
}

bool MiniInfraApp::reload_config(const ConfigPatch& patch, std::string* err_out) {
    return config_.update(patch, err_out);
}

void MiniInfraApp::on_shutdown(std::function<void()> hook) {
    std::lock_guard<std::mutex> lock(hooks_mu_);
    shutdown_hooks_.push_back(std::move(hook));
}

void MiniInfraApp::shutdown() {
    AppState expected = AppState::Running;
    if (!state_.compare_exchange_strong(expected, AppState::Stopping)) {
        if (expected == AppState::Starting) {
            state_.store(AppState::Stopped);
        }
        return;
    }
    obs_.set_gauge("app_ready", 0.0);
    obs_.log(LogLevel::Info, "app shutting down", {{"service", service_name_}});
    if (executor_) {
        executor_->shutdown();
    }

    std::vector<std::function<void()>> hooks;
    {
        std::lock_guard<std::mutex> lock(hooks_mu_);
        hooks = std::move(shutdown_hooks_);
    }
    for (auto it = hooks.rbegin(); it != hooks.rend(); ++it) {
        if (*it) (*it)();
    }
    state_.store(AppState::Stopped);
}

}  // namespace archdesign
