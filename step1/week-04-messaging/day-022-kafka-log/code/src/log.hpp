// log.hpp
//
// 一个 partition 的日志：多个 segment + 单调 offset。
// 写入只追加到 active segment；写满后滚动；retention 只删整段。

#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "common.hpp"
#include "log_segment.hpp"

namespace archdesign {

struct LogConfig {
    u64 segment_max_bytes = 1024;
    u64 index_interval_bytes = 128;
    u64 retention_bytes = 0;  // 0 = 不删除
};

struct SegmentInfo {
    Offset base_offset = 0;
    Offset next_offset = 0;
    std::size_t records = 0;
    u64 bytes = 0;
};

class Log {
public:
    explicit Log(LogConfig config = {});

    Offset append(std::string key, std::string value, std::int64_t timestamp_ms);
    std::vector<Record> read(Offset start, std::size_t max_records = 1000,
                             u64 max_bytes = 0) const;

    // 删除 offset 及之后的记录（模拟截断/恢复）。
    bool truncate(Offset offset);
    void enforce_retention();

    Offset log_start_offset() const;
    Offset next_offset() const;
    u64 total_bytes() const;
    std::size_t segment_count() const;
    std::vector<SegmentInfo> segments() const;
    const LogConfig& config() const;

private:
    LogSegment& active();
    void roll();

    LogConfig config_;
    std::vector<std::unique_ptr<LogSegment>> segments_;
    Offset next_offset_ = 0;
    u64 total_bytes_ = 0;
};

}  // namespace archdesign
