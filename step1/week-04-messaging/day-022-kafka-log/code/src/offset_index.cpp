#include "offset_index.hpp"

#include <algorithm>

namespace archdesign {

OffsetIndex::OffsetIndex(u64 interval_bytes) : interval_bytes_(interval_bytes == 0 ? 1 : interval_bytes) {}

bool OffsetIndex::append(Offset offset, u64 position) {
    if (!entries_.empty()) {
        const IndexEntry& last = entries_.back();
        if (offset <= last.offset) return false;
        if (position < last.position) return false;
        if (position - last.position < interval_bytes_) return false;
    }
    entries_.push_back(IndexEntry{offset, position});
    return true;
}

std::optional<IndexEntry> OffsetIndex::lookup(Offset target) const {
    if (entries_.empty() || target < entries_.front().offset) return std::nullopt;

    auto it = std::upper_bound(entries_.begin(), entries_.end(), target,
                               [](Offset value, const IndexEntry& entry) {
                                   return value < entry.offset;
                               });
    if (it == entries_.begin()) return std::nullopt;
    return *std::prev(it);
}

std::size_t OffsetIndex::size() const { return entries_.size(); }

u64 OffsetIndex::interval_bytes() const { return interval_bytes_; }

const std::vector<IndexEntry>& OffsetIndex::entries() const { return entries_; }

void OffsetIndex::clear() { entries_.clear(); }

}  // namespace archdesign
