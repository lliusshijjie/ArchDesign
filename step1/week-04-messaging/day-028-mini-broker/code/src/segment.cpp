#include "segment.hpp"

#include <algorithm>
#include <utility>

namespace archdesign {

Segment::Segment(Offset base_offset, u64 index_interval_bytes)
    : base_offset_(base_offset), next_offset_(base_offset),
      index_interval_bytes_(index_interval_bytes == 0 ? 1 : index_interval_bytes) {}

Offset Segment::append(Record record) {
    const u64 position = bytes_;
    record.offset = next_offset_++;
    bytes_ += record_size(record);
    records_.push_back(std::move(record));
    positions_.push_back(position);

    if (index_.empty() || position - index_.back().position >= index_interval_bytes_) {
        index_.push_back(IndexEntry{records_.back().offset, position});
    }
    return records_.back().offset;
}

std::vector<Record> Segment::read(Offset start, std::size_t count) const {
    std::vector<Record> out;
    if (count == 0) return out;

    std::size_t from = 0;
    if (start >= base_offset_) {
        auto it = std::upper_bound(index_.begin(), index_.end(), start,
                                   [](Offset value, const IndexEntry& entry) {
                                       return value < entry.offset;
                                   });
        if (it != index_.begin()) {
            const IndexEntry& entry = *std::prev(it);
            const auto pos = std::lower_bound(positions_.begin(), positions_.end(), entry.position);
            from = static_cast<std::size_t>(pos - positions_.begin());
        }
    }

    auto it = std::lower_bound(records_.begin() + static_cast<std::ptrdiff_t>(from),
                               records_.end(), start,
                               [](const Record& record, Offset wanted) {
                                   return record.offset < wanted;
                               });
    for (; it != records_.end() && out.size() < count; ++it) out.push_back(*it);
    return out;
}

std::optional<IndexEntry> Segment::index_lookup(Offset offset) const {
    if (index_.empty()) return std::nullopt;
    auto it = std::upper_bound(index_.begin(), index_.end(), offset,
                               [](Offset value, const IndexEntry& entry) {
                                   return value < entry.offset;
                               });
    if (it == index_.begin()) return std::nullopt;
    return *std::prev(it);
}

Offset Segment::base_offset() const { return base_offset_; }

Offset Segment::next_offset() const { return next_offset_; }

std::size_t Segment::size() const { return records_.size(); }

u64 Segment::bytes() const { return bytes_; }

bool Segment::empty() const { return records_.empty(); }

const std::vector<Record>& Segment::records() const { return records_; }

const std::vector<IndexEntry>& Segment::index_entries() const { return index_; }

void Segment::rebuild_index() {
    index_.clear();
    positions_.clear();
    u64 position = 0;
    for (const Record& record : records_) {
        positions_.push_back(position);
        if (index_.empty() || position - index_.back().position >= index_interval_bytes_) {
            index_.push_back(IndexEntry{record.offset, position});
        }
        position += record_size(record);
    }
}

}  // namespace archdesign
