#include "log_segment.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

LogSegment::LogSegment(Offset base_offset, u64 index_interval_bytes)
    : base_offset_(base_offset), next_offset_(base_offset),
      index_interval_bytes_(index_interval_bytes), index_(index_interval_bytes) {}

Offset LogSegment::append(Record record) {
    const u64 position = bytes_;
    record.offset = next_offset_++;
    bytes_ += record_size(record);
    records_.push_back(std::move(record));
    positions_.push_back(position);
    (void)index_.append(records_.back().offset, position);
    return records_.back().offset;
}

std::vector<Record> LogSegment::read(Offset start, std::size_t max_records,
                                     u64 max_bytes) const {
    std::vector<Record> out;
    if (max_records == 0) max_records = static_cast<std::size_t>(-1);

    std::size_t from = 0;
    if (const auto indexed = index_.lookup(start); indexed) {
        const auto pos_it = std::lower_bound(positions_.begin(), positions_.end(),
                                             indexed->position);
        from = static_cast<std::size_t>(pos_it - positions_.begin());
        if (from > records_.size()) from = records_.size();
    }

    auto it = std::lower_bound(records_.begin() + static_cast<std::ptrdiff_t>(from),
                               records_.end(), start,
                               [](const Record& record, Offset wanted) {
                                   return record.offset < wanted;
                               });
    u64 used = 0;
    for (; it != records_.end() && out.size() < max_records; ++it) {
        const u64 size = record_size(*it);
        if (max_bytes != 0 && !out.empty() && used + size > max_bytes) break;
        if (max_bytes != 0 && out.empty() && size > max_bytes) {
            out.push_back(*it);  // 至少返回一条，避免调用方死循环
            break;
        }
        out.push_back(*it);
        used += size;
    }
    return out;
}

bool LogSegment::truncate_to(Offset offset) {
    auto it = std::lower_bound(records_.begin(), records_.end(), offset,
                               [](const Record& record, Offset wanted) {
                                   return record.offset < wanted;
                               });
    if (it == records_.end()) return false;
    const auto keep = static_cast<std::size_t>(it - records_.begin());
    records_.erase(it, records_.end());
    if (positions_.size() > keep) positions_.resize(keep);
    next_offset_ = records_.empty() ? base_offset_ : records_.back().offset + 1;
    bytes_ = 0;
    for (const Record& record : records_) bytes_ += record_size(record);
    rebuild_index();
    return true;
}

Offset LogSegment::base_offset() const { return base_offset_; }

Offset LogSegment::next_offset() const { return next_offset_; }

Offset LogSegment::last_offset() const { return next_offset_ - 1; }

std::size_t LogSegment::record_count() const { return records_.size(); }

u64 LogSegment::byte_size() const { return bytes_; }

bool LogSegment::empty() const { return records_.empty(); }

const OffsetIndex& LogSegment::index() const { return index_; }

const std::vector<Record>& LogSegment::records() const { return records_; }

std::optional<IndexEntry> LogSegment::index_lookup(Offset offset) const {
    return index_.lookup(offset);
}

void LogSegment::rebuild_index() {
    index_.clear();
    positions_.clear();
    positions_.reserve(records_.size());
    u64 position = 0;
    for (const Record& record : records_) {
        positions_.push_back(position);
        (void)index_.append(record.offset, position);
        position += record_size(record);
    }
}

}  // namespace archdesign
