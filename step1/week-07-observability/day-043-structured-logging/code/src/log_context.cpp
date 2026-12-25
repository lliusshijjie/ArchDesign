#include "log_context.hpp"

#include <utility>

namespace archdesign {

LogContext::ScopeGuard::ScopeGuard(LogContext& ctx, std::string key, FieldValue value)
    : ctx_(ctx), key_(std::move(key)) {
    auto it = ctx_.fields_.find(key_);
    if (it != ctx_.fields_.end()) previous_ = it->second;
    ctx_.fields_[key_] = std::move(value);
}

LogContext::ScopeGuard::~ScopeGuard() {
    if (previous_.has_value()) {
        ctx_.fields_[key_] = std::move(*previous_);
    } else {
        ctx_.fields_.erase(key_);
    }
}

LogContext::TraceGuard::TraceGuard(LogContext& ctx, std::string trace_id, std::string span_id)
    : ctx_(ctx), prev_trace_(ctx.trace_id_), prev_span_(ctx.span_id_) {
    ctx_.trace_id_ = std::move(trace_id);
    ctx_.span_id_ = std::move(span_id);
}

LogContext::TraceGuard::~TraceGuard() {
    ctx_.trace_id_ = std::move(prev_trace_);
    ctx_.span_id_ = std::move(prev_span_);
}

LogContext::RestoreGuard::RestoreGuard(LogContext& ctx, ContextSnapshot snapshot)
    : ctx_(ctx), previous_(ctx.capture()) {
    ctx_.restore(snapshot);
}

LogContext::RestoreGuard::~RestoreGuard() { ctx_.restore(previous_); }

void LogContext::set_trace(std::string trace_id, std::string span_id) {
    trace_id_ = std::move(trace_id);
    span_id_ = std::move(span_id);
}

const std::string& LogContext::trace_id() const { return trace_id_; }
const std::string& LogContext::span_id() const { return span_id_; }
const std::map<std::string, FieldValue>& LogContext::fields() const { return fields_; }

ContextSnapshot LogContext::capture() const {
    return ContextSnapshot{trace_id_, span_id_, fields_};
}

void LogContext::restore(const ContextSnapshot& snapshot) {
    trace_id_ = snapshot.trace_id;
    span_id_ = snapshot.span_id;
    fields_ = snapshot.fields;
}

}  // namespace archdesign
