// toolkit.hpp
//
// Day 55 迷你基础设施应用框架：组合 ConfigStore、Observability、Executor、TimerService 与 LIFO 关闭钩子。

#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common.hpp"
#include "config_store.hpp"
#include "executor.hpp"
#include "observability.hpp"
#include "timer_service.hpp"

namespace archdesign {

class MiniInfraApp {
public:
    MiniInfraApp(std::string service_name, std::size_t threads = 4, std::size_t max_queue = 64,
                 RejectPolicy policy = RejectPolicy::Reject);
    ~MiniInfraApp();

    void start();
    bool submit_work(const std::string& op_name, std::function<void()> fn);
    TimerId schedule_periodic(Ms period_ms, std::function<void()> fn);
    bool reload_config(const ConfigPatch& patch, std::string* err_out = nullptr);
    void on_shutdown(std::function<void()> hook);
    void shutdown();

    AppState state() const { return state_.load(); }
    ConfigStore& config() { return config_; }
    InfraObservability& obs() { return obs_; }
    TimerService& timers() { return timers_; }
    Executor& executor() { return *executor_; }

private:
    std::string service_name_;
    std::size_t threads_;
    std::size_t max_queue_;
    RejectPolicy policy_;
    std::atomic<AppState> state_{AppState::Starting};

    ConfigStore config_;
    InfraObservability obs_;
    TimerService timers_;
    std::unique_ptr<Executor> executor_;

    std::mutex hooks_mu_;
    std::vector<std::function<void()>> shutdown_hooks_;
};

}  // namespace archdesign
