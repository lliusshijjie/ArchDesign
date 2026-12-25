#include "tracer.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace archdesign {

namespace {

std::uint64_t fnv1a_64(const std::string& s) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : s) {
        hash ^= static_cast<std::uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::string to_hex_64(std::uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return std::string(buf);
}

}  // namespace

HeadSampler::HeadSampler(SamplerMode mode, double ratio)
    : mode_(mode), ratio_(std::clamp(ratio, 0.0, 1.0)) {}

bool HeadSampler::ratio_decision(const std::string& trace_id) const {
    if (ratio_ <= 0.0) return false;
    if (ratio_ >= 1.0) return true;
    const double frac =
        static_cast<double>(fnv1a_64(trace_id) % 10000ULL) / 10000.0;
    return frac < ratio_;
}

bool HeadSampler::should_sample(const std::string& trace_id,
                                const std::optional<SpanContext>& parent) const {
    switch (mode_) {
        case SamplerMode::AlwaysOn:
            return true;
        case SamplerMode::AlwaysOff:
            return false;
        case SamplerMode::TraceIdRatio:
            return ratio_decision(trace_id);
        case SamplerMode::ParentBased:
            if (parent.has_value()) return parent->is_sampled();
            return ratio_decision(trace_id);
    }
    return true;
}

Tracer::Tracer(std::string service_name, HeadSampler sampler, std::uint64_t seed)
    : service_name_(std::move(service_name)), sampler_(sampler), rng_(seed) {}

void Tracer::set_sink(SpanSink sink) { sink_ = std::move(sink); }

std::string Tracer::next_trace_id() {
    std::uint64_t hi = rng_();
    std::uint64_t lo = rng_();
    if (hi == 0 && lo == 0) lo = 1;
    return to_hex_64(hi) + to_hex_64(lo);
}

std::string Tracer::next_span_id() {
    std::uint64_t id = rng_();
    if (id == 0) id = 1;
    return to_hex_64(id);
}

Span Tracer::start_root_span(const std::string& name, Ms start_ms) {
    Span s;
    s.trace_id = next_trace_id();
    s.span_id = next_span_id();
    s.name = name;
    s.service = service_name_;
    s.start_ms = start_ms;
    s.sampled = sampler_.should_sample(s.trace_id, std::nullopt);
    return s;
}

Span Tracer::start_child_span(const SpanContext& parent, const std::string& name, Ms start_ms) {
    Span s;
    s.trace_id = parent.trace_id;
    s.span_id = next_span_id();
    s.parent_span_id = parent.span_id;
    s.name = name;
    s.service = service_name_;
    s.start_ms = start_ms;
    s.sampled = sampler_.should_sample(s.trace_id, parent);
    return s;
}

void Tracer::end_span(Span& span, Ms end_ms) {
    span.end_ms = end_ms;
    if (sink_) sink_(span);
}

}  // namespace archdesign
