// logger.hpp
//
// 突发采样器（BurstSampler）与结构化日志器（级别过滤 -> 上下文合并 -> 脱敏 -> 采样 -> JSON）。

#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "log_context.hpp"
#include "redactor.hpp"

namespace archdesign {

class BurstSampler {
public:
    explicit BurstSampler(SamplerConfig config = {});
    bool should_log(LogLevel level, const std::string& key, Ms now_ms);

private:
    struct WindowState {
        Ms window_start_ms = 0;
        std::uint64_t count = 0;
        bool initialized = false;
    };

    SamplerConfig config_;
    std::map<std::pair<int, std::string>, WindowState> states_;
};

class StructuredLogger {
public:
    using SinkFn = std::function<void(const std::string& json_line)>;

    StructuredLogger(std::string name, LogLevel min_level, LogContext& ctx,
                     SamplerConfig sampler_cfg = {}, std::size_t max_value_len = 256);

    void set_sink(SinkFn sink);
    bool log(LogLevel level, const std::string& message, std::vector<Field> fields, Ms now_ms);

    const std::vector<std::string>& lines() const;
    const LoggerMetrics& metrics() const;
    void clear_lines();

private:
    std::string name_;
    LogLevel min_level_;
    LogContext& ctx_;
    Redactor redactor_;
    BurstSampler sampler_;
    SinkFn sink_;
    std::vector<std::string> lines_;
    LoggerMetrics metrics_;
};

}  // namespace archdesign
