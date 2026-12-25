// tracer.hpp
//
// 头部采样器（AlwaysOn/AlwaysOff/TraceIdRatio/ParentBased）与 Tracer。

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>

#include "common.hpp"

namespace archdesign {

enum class SamplerMode {
    AlwaysOn,
    AlwaysOff,
    TraceIdRatio,
    ParentBased
};

class HeadSampler {
public:
    explicit HeadSampler(SamplerMode mode = SamplerMode::AlwaysOn, double ratio = 1.0);

    bool should_sample(const std::string& trace_id,
                       const std::optional<SpanContext>& parent) const;

private:
    bool ratio_decision(const std::string& trace_id) const;

    SamplerMode mode_;
    double ratio_;
};

class Tracer {
public:
    using SpanSink = std::function<void(const Span&)>;

    explicit Tracer(std::string service_name, HeadSampler sampler = HeadSampler(),
                    std::uint64_t seed = 42);

    void set_sink(SpanSink sink);

    Span start_root_span(const std::string& name, Ms start_ms);
    Span start_child_span(const SpanContext& parent, const std::string& name, Ms start_ms);
    void end_span(Span& span, Ms end_ms);

    std::string next_trace_id();
    std::string next_span_id();

private:
    std::string service_name_;
    HeadSampler sampler_;
    std::mt19937_64 rng_;
    SpanSink sink_;
};

}  // namespace archdesign
