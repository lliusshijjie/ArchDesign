// segment.hpp
//
// Mini Broker 的单个 segment：按 offset 有序的追加日志 + 稀疏索引。
// 直接复用 Day 22 的 LogSegment / OffsetIndex 思想。

#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct IndexEntry {
    Offset offset = 0;
    u64 position = 0;
};

class Segment {
public:
    Segment(Offset base_offset, u64 index_interval_bytes);

    Offset append(Record record);
    std::vector<Record> read(Offset start, std::size_t count) const;
    std::optional<IndexEntry> index_lookup(Offset offset) const;
    void rebuild_index();

    Offset base_offset() const;
    Offset next_offset() const;
    std::size_t size() const;
    u64 bytes() const;
    bool empty() const;
    const std::vector<Record>& records() const;
    const std::vector<IndexEntry>& index_entries() const;

private:
    Offset base_offset_;
    Offset next_offset_;
    u64 index_interval_bytes_;
    u64 bytes_ = 0;
    std::vector<Record> records_;
    std::vector<u64> positions_;
    std::vector<IndexEntry> index_;
};

}  // namespace archdesign
