// collector.hpp
//
// 尾部采样 Collector（KeepErrors / KeepSlow / 内存上限淘汰）与 TraceTree 重建。

#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "common.hpp"

namespace archdesign {

class TraceCollector {
public:
    explicit TraceCollector(TailSampleConfig config = {});

    void ingest(const Span& span, Ms now_ms);
    void flush(Ms now_ms);

    const std::map<std::string, std::vector<Span>>& kept_traces() const;
    std::uint64_t kept_count() const;
    std::uint64_t dropped_count() const;
    std::uint64_t evicted_count() const;
    std::size_t buffered_count() const;

private:
    struct BufferedTrace {
        Ms first_seen_ms = 0;
        std::vector<Span> spans;
    };

    bool should_keep(const std::string& trace_id, const std::vector<Span>& spans) const;

    TailSampleConfig config_;
    std::map<std::string, BufferedTrace> buffer_;
    std::deque<std::string> arrival_order_;
    std::map<std::string, std::vector<Span>> kept_;
    std::uint64_t kept_count_ = 0;
    std::uint64_t dropped_count_ = 0;
    std::uint64_t evicted_count_ = 0;
};

struct TraceTree {
    std::vector<std::string> roots;
    std::vector<std::string> orphans;
    std::map<std::string, std::vector<std::string>> children;
    Ms total_duration_ms = 0;
};

TraceTree build_trace_tree(const std::vector<Span>& spans);

}  // namespace archdesign
