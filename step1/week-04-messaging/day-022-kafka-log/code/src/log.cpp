#include "log.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

Log::Log(LogConfig config) : config_(std::move(config)) {}

LogSegment& Log::active() {
    if (segments_.empty()) {
        segments_.push_back(std::make_unique<LogSegment>(next_offset_, config_.index_interval_bytes));
    }
    return *segments_.back();
}

void Log::roll() {
    segments_.push_back(std::make_unique<LogSegment>(next_offset_, config_.index_interval_bytes));
}

Offset Log::append(std::string key, std::string value, std::int64_t timestamp_ms) {
    Record record{next_offset_, std::move(key), std::move(value), timestamp_ms};
    const u64 size = record_size(record);

    if (!segments_.empty() && !segments_.back()->empty() && config_.segment_max_bytes != 0 &&
        segments_.back()->byte_size() + size > config_.segment_max_bytes) {
        roll();
    }

    LogSegment& segment = active();
    const Offset offset = segment.append(std::move(record));
    next_offset_ = offset + 1;
    total_bytes_ += size;
    enforce_retention();
    return offset;
}

std::vector<Record> Log::read(Offset start, std::size_t max_records, u64 max_bytes) const {
    std::vector<Record> out;
    if (max_records == 0) return out;

    u64 used = 0;
    for (const auto& segment : segments_) {
        if (segment->next_offset() <= start) continue;
        if (max_bytes != 0 && used >= max_bytes) break;
        const std::size_t remaining = max_records - out.size();
        if (remaining == 0) break;
        const u64 budget = max_bytes == 0 ? 0 : max_bytes - used;
        const std::vector<Record> part = segment->read(start, remaining, budget);
        out.insert(out.end(), part.begin(), part.end());
        for (const Record& record : part) used += record_size(record);
        if (out.size() >= max_records) break;
    }
    return out;
}

bool Log::truncate(Offset offset) {
    if (offset >= next_offset_) return false;
    if (offset < log_start_offset()) offset = log_start_offset();

    std::vector<std::unique_ptr<LogSegment>> kept;
    for (auto& segment : segments_) {
        if (segment->next_offset() <= offset) {
            kept.push_back(std::move(segment));
            continue;
        }
        if (segment->base_offset() < offset) {
            (void)segment->truncate_to(offset);
            if (!segment->empty()) kept.push_back(std::move(segment));
        }
    }
    segments_ = std::move(kept);
    next_offset_ = offset;
    total_bytes_ = 0;
    for (const auto& segment : segments_) total_bytes_ += segment->byte_size();
    return true;
}

void Log::enforce_retention() {
    if (config_.retention_bytes == 0) return;
    while (total_bytes_ > config_.retention_bytes && segments_.size() > 1) {
        total_bytes_ -= segments_.front()->byte_size();
        segments_.erase(segments_.begin());
    }
}

Offset Log::log_start_offset() const {
    return segments_.empty() ? next_offset_ : segments_.front()->base_offset();
}

Offset Log::next_offset() const { return next_offset_; }

u64 Log::total_bytes() const { return total_bytes_; }

std::size_t Log::segment_count() const { return segments_.size(); }

std::vector<SegmentInfo> Log::segments() const {
    std::vector<SegmentInfo> out;
    out.reserve(segments_.size());
    for (const auto& segment : segments_) {
        out.push_back(SegmentInfo{segment->base_offset(), segment->next_offset(),
                                  segment->record_count(), segment->byte_size()});
    }
    return out;
}

const LogConfig& Log::config() const { return config_; }

}  // namespace archdesign
