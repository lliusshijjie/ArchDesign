// log_segment.hpp
//
// 一个只追加的段：base offset、记录、字节数、稀疏 offset 索引。
// 段一旦写满就“封口”，Log 会创建下一个段；删除也以段为单位。

#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "common.hpp"
#include "offset_index.hpp"

namespace archdesign {

class LogSegment {
public:
    LogSegment(Offset base_offset, u64 index_interval_bytes);

    Offset append(Record record);
    std::vector<Record> read(Offset start, std::size_t max_records, u64 max_bytes) const;
    bool truncate_to(Offset offset);

    Offset base_offset() const;
    Offset next_offset() const;
    Offset last_offset() const;
    std::size_t record_count() const;
    u64 byte_size() const;
    bool empty() const;
    const OffsetIndex& index() const;
    const std::vector<Record>& records() const;

    std::optional<IndexEntry> index_lookup(Offset offset) const;

private:
    void rebuild_index();

    Offset base_offset_;
    Offset next_offset_;
    u64 index_interval_bytes_;
    u64 bytes_ = 0;
    std::vector<Record> records_;
    std::vector<u64> positions_;  // 与 records_ 平行的物理位置，供索引定位后跳转
    OffsetIndex index_;
};

}  // namespace archdesign
