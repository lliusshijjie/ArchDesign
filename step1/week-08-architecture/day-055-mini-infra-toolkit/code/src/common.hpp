// common.hpp
//
// Day 55 迷你基础设施工具箱核心类型。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Ms = std::int64_t;
using TimerId = std::uint64_t;

enum class RejectPolicy {
    Reject,
    CallerRuns
};

enum class LogLevel {
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3
};

enum class AppState {
    Starting,
    Running,
    Stopping,
    Stopped
};

inline const char* log_level_name(LogLevel lv) {
    switch (lv) {
        case LogLevel::Debug: return "debug";
        case LogLevel::Info: return "info";
        case LogLevel::Warn: return "warn";
        case LogLevel::Error: return "error";
    }
    return "info";
}

inline LogLevel parse_log_level(const std::string& s) {
    if (s == "debug" || s == "DEBUG") return LogLevel::Debug;
    if (s == "warn" || s == "WARN") return LogLevel::Warn;
    if (s == "error" || s == "ERROR") return LogLevel::Error;
    return LogLevel::Info;
}

}  // namespace archdesign
