// common.hpp
//
// 可观测、可扩展服务骨架（Week 07 复盘）的最小类型定义。

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>

namespace archdesign {

using Ms = std::int64_t;
using Headers = std::map<std::string, std::string>;

enum class Priority {
    BestEffort = 0,
    Normal = 1,
    Critical = 2
};

enum class ServiceState {
    Starting,
    Running,
    PreStopWait,
    Draining,
    Stopped
};

struct ServiceRequest {
    std::string route;
    Headers headers;
    std::string body;
    Priority priority = Priority::Normal;
    Ms now_ms = 0;
    Ms simulated_latency_ms = 5;
};

struct ServiceResponse {
    int status = 200;
    Headers headers;
    std::string body;
    std::string trace_id;
    std::string span_id;
};

struct ServiceConfig {
    std::string service_name = "archdesign-svc";
    double initial_concurrency = 8.0;
    double min_concurrency = 2.0;
    double max_concurrency = 64.0;
    double vegas_alpha = 2.0;
    double vegas_beta = 4.0;
    int critical_reserved_slots = 1;
    Ms pre_stop_delay_ms = 500;
    Ms drain_timeout_ms = 2000;
    Ms tail_slow_threshold_ms = 100;
    bool keep_logs = true;
};

enum class PluginDecision {
    Continue,
    StopIteration
};

struct PluginEntry {
    std::string name;
    int priority = 100;
    bool fail_closed = false;
    std::function<PluginDecision(ServiceRequest&, ServiceResponse&)> on_request;
    std::function<void(ServiceRequest&, ServiceResponse&)> on_response;
};

}  // namespace archdesign
