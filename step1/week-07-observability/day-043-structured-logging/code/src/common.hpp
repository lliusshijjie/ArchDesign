// common.hpp
//
// 结构化日志的最小类型：LogLevel、FieldValue、LogEvent、SamplerConfig 与指标。

#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace archdesign {

using Ms = std::int64_t;

enum class LogLevel {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Fatal = 5
};

inline const char* level_to_string(LogLevel level) {
    switch (level) {
        case LogLevel::Trace:
            return "TRACE";
        case LogLevel::Debug:
            return "DEBUG";
        case LogLevel::Info:
            return "INFO";
        case LogLevel::Warn:
            return "WARN";
        case LogLevel::Error:
            return "ERROR";
        case LogLevel::Fatal:
            return "FATAL";
    }
    return "INFO";
}

using FieldValue = std::variant<std::string, std::int64_t, double, bool>;

struct Field {
    std::string key;
    FieldValue value;
};

struct LogEvent {
    Ms timestamp_ms = 0;
    LogLevel level = LogLevel::Info;
    std::string logger;
    std::string message;
    std::string trace_id;
    std::string span_id;
    std::vector<Field> fields;
};

struct SamplerConfig {
    Ms window_ms = 1000;
    std::uint64_t initial_burst = 5;
    std::uint64_t thereafter_every = 10;
    LogLevel never_sample_at_or_above = LogLevel::Error;
};

struct LoggerMetrics {
    std::uint64_t emitted = 0;
    std::uint64_t dropped_level = 0;
    std::uint64_t dropped_sampled = 0;
    std::uint64_t redactions = 0;
};

}  // namespace archdesign
