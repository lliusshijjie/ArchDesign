// service.hpp
//
// 可观测、可扩展服务骨架：生命周期/优雅关闭 + W3C Tracing + 自适应背压 +
// 插件链故障隔离 + RED Metrics（基数安全）+ 脱敏结构化日志。

#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "admission.hpp"
#include "common.hpp"
#include "telemetry.hpp"

namespace archdesign {

class ObservableService {
public:
    using Handler = std::function<ServiceResponse(const ServiceRequest&)>;

    explicit ObservableService(ServiceConfig cfg = {});

    void register_route(const std::string& path, Handler handler);
    void add_plugin(PluginEntry plugin);
    void register_shutdown_hook(std::string name, std::function<void()> fn);

    void start();
    void begin_shutdown(Ms now_ms);
    void advance_time(Ms now_ms);

    bool liveness_ok() const;
    bool readiness_ok() const;
    ServiceState state() const;

    ServiceResponse handle(ServiceRequest req);

    // 确定性在途请求占位辅助（用于模拟慢请求期间的过载与优雅关闭）。
    bool hold_in_flight(Priority priority = Priority::Normal);
    void release_in_flight(Ms rtt_ms = 5);

    const TelemetryHub& telemetry() const;
    const AdmissionController& admission() const;
    std::uint64_t plugin_faults() const;
    std::uint64_t aborted_on_shutdown() const;
    std::uint64_t hooks_executed() const;

private:
    void enter_draining(Ms now_ms);
    void finish_stopped();

    ServiceConfig cfg_;
    ServiceState state_ = ServiceState::Starting;
    Ms pre_stop_until_ms_ = 0;
    Ms drain_deadline_ms_ = 0;
    bool hooks_ran_ = false;
    std::uint64_t plugin_faults_ = 0;
    std::uint64_t aborted_on_shutdown_ = 0;
    std::uint64_t hooks_executed_ = 0;

    TelemetryHub telemetry_;
    AdmissionController admission_;
    std::map<std::string, Handler> routes_;
    std::vector<PluginEntry> plugins_;
    std::vector<std::pair<std::string, std::function<void()>>> hooks_;
};

}  // namespace archdesign
