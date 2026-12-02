// common.hpp
//
// Kafka 风格日志的最小类型：partition offset 是 int64，record 是 key/value/timestamp。
// 本课不实现 Kafka 的 RecordBatch 压缩格式，只保留“按 offset 追加/读取”的语义。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Offset = std::int64_t;
using u64 = std::uint64_t;

struct Record {
    Offset offset = -1;
    std::string key;
    std::string value;
    std::int64_t timestamp_ms = 0;
};

inline u64 record_size(const Record& record) {
    // 近似磁盘/网络字节：offset(8) + timestamp(8) + 两个长度(8) + key/value。
    return 24 + record.key.size() + record.value.size();
}

}  // namespace archdesign
