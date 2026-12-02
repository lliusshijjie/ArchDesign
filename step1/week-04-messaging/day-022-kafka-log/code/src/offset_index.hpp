// offset_index.hpp
//
// Kafka 的 OffsetIndex 是稀疏索引：不是每条消息都记，而是每隔
// index.interval.bytes 记一个 (offset -> 文件物理位置)。
//
// 查找时先二分找到“不大于目标 offset 的最后一个索引项”，
// 再从那个物理位置往后扫；用少量内存换“不用从段头扫”。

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

class OffsetIndex {
public:
    explicit OffsetIndex(u64 interval_bytes = 128);

    bool append(Offset offset, u64 position);
    std::optional<IndexEntry> lookup(Offset target) const;

    std::size_t size() const;
    u64 interval_bytes() const;
    const std::vector<IndexEntry>& entries() const;
    void clear();

private:
    std::vector<IndexEntry> entries_;
    u64 interval_bytes_;
};

}  // namespace archdesign
