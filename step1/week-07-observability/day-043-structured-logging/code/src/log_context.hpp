// log_context.hpp
//
// 结构化日志上下文（MDC）：RAII ScopeGuard 精确恢复被覆盖字段，支持异步快照传播。

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct ContextSnapshot {
    std::string trace_id;
    std::string span_id;
    std::map<std::string, FieldValue> fields;
};

class LogContext {
public:
    class ScopeGuard {
    public:
        ScopeGuard(LogContext& ctx, std::string key, FieldValue value);
        ~ScopeGuard();
        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;

    private:
        LogContext& ctx_;
        std::string key_;
        std::optional<FieldValue> previous_;
    };

    class TraceGuard {
    public:
        TraceGuard(LogContext& ctx, std::string trace_id, std::string span_id);
        ~TraceGuard();
        TraceGuard(const TraceGuard&) = delete;
        TraceGuard& operator=(const TraceGuard&) = delete;

    private:
        LogContext& ctx_;
        std::string prev_trace_;
        std::string prev_span_;
    };

    class RestoreGuard {
    public:
        RestoreGuard(LogContext& ctx, ContextSnapshot snapshot);
        ~RestoreGuard();
        RestoreGuard(const RestoreGuard&) = delete;
        RestoreGuard& operator=(const RestoreGuard&) = delete;

    private:
        LogContext& ctx_;
        ContextSnapshot previous_;
    };

    void set_trace(std::string trace_id, std::string span_id);
    const std::string& trace_id() const;
    const std::string& span_id() const;
    const std::map<std::string, FieldValue>& fields() const;

    ContextSnapshot capture() const;
    void restore(const ContextSnapshot& snapshot);

private:
    std::string trace_id_;
    std::string span_id_;
    std::map<std::string, FieldValue> fields_;
};

}  // namespace archdesign
