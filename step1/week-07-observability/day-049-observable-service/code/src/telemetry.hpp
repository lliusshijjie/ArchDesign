// telemetry.hpp
//
// 统一 TelemetryHub：W3C traceparent、尾部采样、PII 脱敏 JSON 日志与基数安全 Prometheus RED 指标。

#pragma once

#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct SpanRecord {
    std::string trace_id;
    std::string span_id;
    std::string parent_span_id;
    std::string route;
    int status = 200;
    Ms duration_ms = 0;
};

class TelemetryHub {
public:
    explicit TelemetryHub(std::string service_name, Ms slow_threshold_ms = 100,
                          bool keep_logs = true, std::uint64_t seed = 42);

    std::pair<std::string, std::string> extract_or_start_trace(const Headers& headers,
                                                               std::string& parent_span_id);
    void record_request(const std::string& route_label, int status, Ms latency_ms, Ms now_ms,
                        const std::string& trace_id, const std::string& span_id,
                        const std::string& parent_span_id, const std::string& message);

    std::string scrape_prometheus() const;

    const std::vector<std::string>& logs() const;
    const std::vector<SpanRecord>& kept_traces() const;
    std::uint64_t dropped_traces() const;
    std::uint64_t total_requests() const;
    std::uint64_t total_errors() const;

private:
    struct RouteStats {
        std::uint64_t requests = 0;
        std::uint64_t errors = 0;
        std::vector<std::uint64_t> buckets;  // <=10, <=50, <=100, <=500, +Inf
        std::string last_exemplar_trace;
        double sum_ms = 0.0;
    };

    std::string next_hex64();
    static std::string scrub_pii(const std::string& text);
    static std::string escape_json(const std::string& text);

    std::string service_name_;
    Ms slow_threshold_ms_;
    bool keep_logs_;
    std::mt19937_64 rng_;

    std::vector<std::string> logs_;
    std::vector<SpanRecord> kept_traces_;
    std::uint64_t dropped_traces_ = 0;
    std::uint64_t total_requests_ = 0;
    std::uint64_t total_errors_ = 0;
    std::map<std::string, RouteStats> routes_;
};

}  // namespace archdesign
