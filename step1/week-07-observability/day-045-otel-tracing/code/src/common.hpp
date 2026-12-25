// common.hpp
//
// OpenTelemetry 最小类型：SpanContext、Span、SpanEvent 与 TailSampleConfig。

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace archdesign {

using Ms = std::int64_t;
using Headers = std::map<std::string, std::string>;

enum class SpanStatus {
    Unset,
    Ok,
    Error
};

struct SpanContext {
    std::string trace_id;  // 32 位小写十六进制
    std::string span_id;   // 16 位小写十六进制
    std::uint8_t trace_flags = 0;

    bool is_sampled() const { return (trace_flags & 0x01u) != 0; }
};

struct SpanEvent {
    Ms timestamp_ms = 0;
    std::string name;
};

struct Span {
    std::string trace_id;
    std::string span_id;
    std::string parent_span_id;
    std::string name;
    std::string service;
    Ms start_ms = 0;
    Ms end_ms = 0;
    SpanStatus status = SpanStatus::Unset;
    bool sampled = true;
    std::map<std::string, std::string> attributes;
    std::vector<SpanEvent> events;

    SpanContext context() const {
        return SpanContext{trace_id, span_id, static_cast<std::uint8_t>(sampled ? 1 : 0)};
    }
    Ms duration_ms() const { return end_ms >= start_ms ? (end_ms - start_ms) : 0; }
};

struct TailSampleConfig {
    Ms decision_wait_ms = 100;
    Ms slow_threshold_ms = 200;
    double baseline_ratio = 0.0;
    std::size_t max_buffered_traces = 1000;
};

}  // namespace archdesign
