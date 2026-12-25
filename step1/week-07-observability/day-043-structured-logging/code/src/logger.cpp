#include "logger.hpp"

#include <utility>

#include "json_formatter.hpp"

namespace archdesign {

BurstSampler::BurstSampler(SamplerConfig config) : config_(config) {}

bool BurstSampler::should_log(LogLevel level, const std::string& key, Ms now_ms) {
    if (level >= config_.never_sample_at_or_above) return true;

    WindowState& st = states_[{static_cast<int>(level), key}];
    if (!st.initialized || (now_ms - st.window_start_ms) >= config_.window_ms) {
        st.initialized = true;
        st.window_start_ms = now_ms;
        st.count = 0;
    }

    ++st.count;
    if (st.count <= config_.initial_burst) return true;
    if (config_.thereafter_every == 0) return false;
    return ((st.count - config_.initial_burst) % config_.thereafter_every) == 0;
}

StructuredLogger::StructuredLogger(std::string name, LogLevel min_level, LogContext& ctx,
                                   SamplerConfig sampler_cfg, std::size_t max_value_len)
    : name_(std::move(name)),
      min_level_(min_level),
      ctx_(ctx),
      redactor_(max_value_len),
      sampler_(sampler_cfg) {}

void StructuredLogger::set_sink(SinkFn sink) { sink_ = std::move(sink); }

bool StructuredLogger::log(LogLevel level, const std::string& message, std::vector<Field> fields,
                           Ms now_ms) {
    if (level < min_level_) {
        ++metrics_.dropped_level;
        return false;
    }

    if (!sampler_.should_log(level, message, now_ms)) {
        ++metrics_.dropped_sampled;
        return false;
    }

    LogEvent event;
    event.timestamp_ms = now_ms;
    event.level = level;
    event.logger = name_;
    event.message = message;
    event.trace_id = ctx_.trace_id();
    event.span_id = ctx_.span_id();

    for (const auto& [k, v] : ctx_.fields()) {
        event.fields.push_back(Field{k, v});
    }
    for (auto& f : fields) {
        event.fields.push_back(std::move(f));
    }

    metrics_.redactions += redactor_.redact_event(event);
    std::string line = format_json_line(event);
    if (sink_) {
        sink_(line);
    } else {
        lines_.push_back(std::move(line));
    }
    ++metrics_.emitted;
    return true;
}

const std::vector<std::string>& StructuredLogger::lines() const { return lines_; }
const LoggerMetrics& StructuredLogger::metrics() const { return metrics_; }
void StructuredLogger::clear_lines() { lines_.clear(); }

}  // namespace archdesign
