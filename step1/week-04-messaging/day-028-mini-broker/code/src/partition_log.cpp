#include "partition_log.hpp"

#include <utility>

namespace archdesign {

PartitionLog::PartitionLog(PartitionConfig config) : config_(config) {}

Offset PartitionLog::append(std::string key, std::string value, i64 now_ms) {
    Record record{next_offset_, std::move(key), std::move(value), now_ms};
    const u64 size = record_size(record);

    if (segments_.empty() ||
        (!segments_.back()->empty() && config_.segment_max_bytes != 0 &&
         segments_.back()->bytes() + size > config_.segment_max_bytes)) {
        const Offset base = segments_.empty() ? next_offset_ : next_offset_;
        segments_.push_back(std::make_unique<Segment>(base, config_.index_interval_bytes));
    }

    const Offset offset = segments_.back()->append(std::move(record));
    next_offset_ = offset + 1;
    total_bytes_ += size;
    enforce_retention();
    return offset;
}

std::vector<Record> PartitionLog::read(Offset start, std::size_t count) const {
    std::vector<Record> out;
    if (count == 0) return out;
    for (const auto& segment : segments_) {
        if (segment->next_offset() <= start) continue;
        const std::size_t remaining = count - out.size();
        if (remaining == 0) break;
        const auto part = segment->read(start, remaining);
        out.insert(out.end(), part.begin(), part.end());
        if (out.size() >= count) break;
    }
    return out;
}

bool PartitionLog::truncate(Offset offset) {
    if (offset >= next_offset_) return false;
    if (offset < earliest_offset()) offset = earliest_offset();

    std::vector<std::unique_ptr<Segment>> kept;
    for (auto& segment : segments_) {
        if (segment->next_offset() <= offset) {
            kept.push_back(std::move(segment));
            continue;
        }
        if (segment->base_offset() < offset) {
            const auto& records = segment->records();
            auto it = records.begin();
            while (it != records.end() && it->offset < offset) ++it;
            if (it != records.begin()) {
                // Mini Broker 的简化：只保留截断点之前的 records，再重建索引。
                const std::vector<Record> prefix(records.begin(), it);
                auto replacement = std::make_unique<Segment>(segment->base_offset(),
                                                             config_.index_interval_bytes);
                for (const Record& record : prefix) {
                    (void)replacement->append(record);
                }
                kept.push_back(std::move(replacement));
            }
        }
    }

    segments_ = std::move(kept);
    next_offset_ = offset;
    total_bytes_ = 0;
    for (const auto& segment : segments_) total_bytes_ += segment->bytes();
    return true;
}

void PartitionLog::enforce_retention() {
    if (config_.retention_bytes == 0) return;
    while (total_bytes_ > config_.retention_bytes && segments_.size() > 1) {
        total_bytes_ -= segments_.front()->bytes();
        segments_.erase(segments_.begin());
    }
}

void PartitionLog::rebuild_index() {
    for (auto& segment : segments_) segment->rebuild_index();
}

Offset PartitionLog::earliest_offset() const {
    return segments_.empty() ? next_offset_ : segments_.front()->base_offset();
}

Offset PartitionLog::next_offset() const { return next_offset_; }

u64 PartitionLog::total_bytes() const { return total_bytes_; }

std::size_t PartitionLog::segment_count() const { return segments_.size(); }

const std::vector<std::unique_ptr<Segment>>& PartitionLog::segments() const {
    return segments_;
}

}  // namespace archdesign
