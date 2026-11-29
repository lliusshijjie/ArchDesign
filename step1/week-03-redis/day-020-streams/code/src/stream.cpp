#include "stream.hpp"

#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace archdesign {

Id Stream::add(std::vector<Field> fields, std::optional<Id> explicit_id,
               std::size_t maxlen, i64 now_ms) {
    Id id;
    if (explicit_id) {
        id = *explicit_id;
        if (id == Id{0, 0}) throw std::runtime_error("XADD ID must be greater than 0-0");
        if (!entries_.empty() && !(last_id_ < id)) {
            throw std::runtime_error("XADD ID must be greater than the last ID");
        }
    } else {
        const std::uint64_t now = static_cast<std::uint64_t>(now_ms < 0 ? 0 : now_ms);
        if (entries_.empty()) {
            id = Id{now, now == 0 ? std::uint64_t{1} : std::uint64_t{0}};  // 0-0 保留给“最小 ID”
        } else if (now > last_id_.ms) {
            id = Id{now, 0};
        } else if (last_id_.seq == UINT64_MAX) {
            id = Id{last_id_.ms + 1, 0};
        } else {
            id = Id{last_id_.ms, last_id_.seq + 1};
        }
    }

    entries_.push_back(Entry{id, std::move(fields)});
    last_id_ = id;
    ++entries_added_;
    if (maxlen > 0) (void)trim_maxlen(maxlen);
    return id;
}

std::vector<Entry> Stream::range(Id start, Id end, std::size_t count) const {
    std::vector<Entry> out;
    if (count == 0) return out;
    for (const Entry& entry : entries_) {
        if (entry.id < start) continue;
        if (end < entry.id) break;
        out.push_back(entry);
        if (out.size() == count) break;
    }
    return out;
}

std::vector<Entry> Stream::after(Id id, std::size_t count) const {
    std::vector<Entry> out;
    if (count == 0) return out;
    for (const Entry& entry : entries_) {
        if (!(id < entry.id)) continue;
        out.push_back(entry);
        if (out.size() == count) break;
    }
    return out;
}

std::optional<Entry> Stream::find(Id id) const {
    auto it = std::lower_bound(entries_.begin(), entries_.end(), id,
                               [](const Entry& entry, Id wanted) { return entry.id < wanted; });
    if (it == entries_.end() || !(it->id == id)) return std::nullopt;
    return *it;
}

bool Stream::del(Id id) {
    auto it = std::lower_bound(entries_.begin(), entries_.end(), id,
                               [](const Entry& entry, Id wanted) { return entry.id < wanted; });
    if (it == entries_.end() || !(it->id == id)) return false;
    entries_.erase(it);
    return true;
}

std::size_t Stream::trim_maxlen(std::size_t maxlen) {
    if (maxlen == 0) return 0;
    std::size_t removed = 0;
    while (entries_.size() > maxlen) {
        entries_.erase(entries_.begin());
        ++removed;
    }
    return removed;
}

std::size_t Stream::trim_minid(Id min_id) {
    std::size_t removed = 0;
    while (!entries_.empty() && entries_.front().id < min_id) {
        entries_.erase(entries_.begin());
        ++removed;
    }
    return removed;
}

std::size_t Stream::size() const { return entries_.size(); }

Id Stream::last_id() const { return last_id_; }

Id Stream::first_id() const { return entries_.empty() ? Id{0, 0} : entries_.front().id; }

std::uint64_t Stream::entries_added() const { return entries_added_; }

}  // namespace archdesign
