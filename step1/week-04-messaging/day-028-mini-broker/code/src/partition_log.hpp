// partition_log.hpp
//
// 一个 partition 的日志：多 segment 滚动 + 按 offset 读 + retention。
// 这是 Mini Broker 的存储层，直接复用 Day 22 的 append-only 思想。

#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "common.hpp"
#include "segment.hpp"

namespace archdesign {

struct PartitionConfig {
    u64 segment_max_bytes = 128;
    u64 index_interval_bytes = 32;
    u64 retention_bytes = 0;  // 0 = 不删除
};

class PartitionLog {
public:
    explicit PartitionLog(PartitionConfig config = {});

    Offset append(std::string key, std::string value, i64 now_ms);
    std::vector<Record> read(Offset start, std::size_t count) const;
    bool truncate(Offset offset);
    void enforce_retention();
    void rebuild_index();

    Offset earliest_offset() const;
    Offset next_offset() const;
    u64 total_bytes() const;
    std::size_t segment_count() const;
    const std::vector<std::unique_ptr<Segment>>& segments() const;

private:
    PartitionConfig config_;
    std::vector<std::unique_ptr<Segment>> segments_;
    Offset next_offset_ = 0;
    u64 total_bytes_ = 0;
};

}  // namespace archdesign
