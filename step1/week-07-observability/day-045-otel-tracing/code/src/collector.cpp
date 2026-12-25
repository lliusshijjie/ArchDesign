#include "collector.hpp"

#include <algorithm>
#include <limits>
#include <set>

namespace archdesign {

namespace {

bool hash_keep(const std::string& trace_id, double ratio) {
    if (ratio <= 0.0) return false;
    if (ratio >= 1.0) return true;
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : trace_id) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return (static_cast<double>(h % 10000ULL) / 10000.0) < ratio;
}

}  // namespace

TraceCollector::TraceCollector(TailSampleConfig config) : config_(config) {}

void TraceCollector::ingest(const Span& span, Ms now_ms) {
    auto it = buffer_.find(span.trace_id);
    if (it == buffer_.end()) {
        while (buffer_.size() >= std::max<std::size_t>(1, config_.max_buffered_traces) &&
               !arrival_order_.empty()) {
            const std::string oldest = arrival_order_.front();
            arrival_order_.pop_front();
            if (buffer_.erase(oldest) > 0) ++evicted_count_;
        }
        BufferedTrace bt;
        bt.first_seen_ms = now_ms;
        bt.spans.push_back(span);
        buffer_.emplace(span.trace_id, std::move(bt));
        arrival_order_.push_back(span.trace_id);
        return;
    }
    it->second.spans.push_back(span);
}

bool TraceCollector::should_keep(const std::string& trace_id,
                                 const std::vector<Span>& spans) const {
    for (const Span& s : spans) {
        if (s.status == SpanStatus::Error) return true;
        if (config_.slow_threshold_ms > 0 && s.duration_ms() >= config_.slow_threshold_ms) {
            return true;
        }
    }
    return hash_keep(trace_id, config_.baseline_ratio);
}

void TraceCollector::flush(Ms now_ms) {
    std::vector<std::string> ready;
    for (const auto& [tid, bt] : buffer_) {
        if ((now_ms - bt.first_seen_ms) >= config_.decision_wait_ms) {
            ready.push_back(tid);
        }
    }
    for (const std::string& tid : ready) {
        auto it = buffer_.find(tid);
        if (it == buffer_.end()) continue;
        if (should_keep(tid, it->second.spans)) {
            kept_[tid] = std::move(it->second.spans);
            ++kept_count_;
        } else {
            ++dropped_count_;
        }
        buffer_.erase(it);
    }
    if (!ready.empty()) {
        std::deque<std::string> remaining;
        for (const std::string& tid : arrival_order_) {
            if (buffer_.count(tid) != 0) remaining.push_back(tid);
        }
        arrival_order_ = std::move(remaining);
    }
}

const std::map<std::string, std::vector<Span>>& TraceCollector::kept_traces() const {
    return kept_;
}
std::uint64_t TraceCollector::kept_count() const { return kept_count_; }
std::uint64_t TraceCollector::dropped_count() const { return dropped_count_; }
std::uint64_t TraceCollector::evicted_count() const { return evicted_count_; }
std::size_t TraceCollector::buffered_count() const { return buffer_.size(); }

TraceTree build_trace_tree(const std::vector<Span>& spans) {
    TraceTree tree;
    if (spans.empty()) return tree;

    std::set<std::string> present;
    Ms min_start = std::numeric_limits<Ms>::max();
    Ms max_end = std::numeric_limits<Ms>::min();
    for (const Span& s : spans) {
        present.insert(s.span_id);
        min_start = std::min(min_start, s.start_ms);
        max_end = std::max(max_end, s.end_ms);
    }
    tree.total_duration_ms = max_end >= min_start ? (max_end - min_start) : 0;

    for (const Span& s : spans) {
        if (s.parent_span_id.empty()) {
            tree.roots.push_back(s.span_id);
        } else if (present.count(s.parent_span_id) == 0) {
            tree.orphans.push_back(s.span_id);
        } else {
            tree.children[s.parent_span_id].push_back(s.span_id);
        }
    }
    return tree;
}

}  // namespace archdesign
