// observability.hpp
//
// Day 55 线程安全统一可观测性门面：脱敏 JSON 日志 + Counter/Gauge/Latency + Prometheus 导出。

#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class InfraObservability {
public:
    void set_min_level(LogLevel level);
    LogLevel min_level() const;

    void log(LogLevel level, const std::string& msg,
             const std::map<std::string, std::string>& fields = {});
    std::vector<std::string> logs() const;

    void inc_counter(const std::string& name, std::int64_t delta = 1);
    void set_gauge(const std::string& name, double value);
    void observe_latency_ms(const std::string& name, double ms);

    std::int64_t counter_value(const std::string& name) const;
    double gauge_value(const std::string& name) const;
    std::string scrape() const;

private:
    struct LatencyAgg {
        std::uint64_t count = 0;
        double sum = 0.0;
        double max_val = 0.0;
    };

    static bool is_sensitive_key(const std::string& key);
    static std::string json_escape(const std::string& s);

    mutable std::mutex mu_;
    LogLevel min_level_ = LogLevel::Info;
    std::vector<std::string> logs_;
    std::map<std::string, std::int64_t> counters_;
    std::map<std::string, double> gauges_;
    std::map<std::string, LatencyAgg> latencies_;
};

}  // namespace archdesign
