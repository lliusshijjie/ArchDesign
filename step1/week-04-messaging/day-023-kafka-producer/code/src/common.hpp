// common.hpp
//
// Day 23 的类型：partition、producer id、batch、ack 模式、发送结果。
// 时间统一用毫秒；offset 是 partition 内逻辑位置。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using i64 = std::int64_t;
using Offset = std::int64_t;
using Partition = std::int32_t;
using ProducerId = std::int64_t;
using u64 = std::uint64_t;

enum class AckMode {
    None,    // acks=0：发出去就不等
    Leader,  // acks=1：leader 写入即返回
    All      // acks=all：ISR 都复制才返回
};

struct Record {
    std::string key;
    std::string value;
    std::int64_t timestamp_ms = 0;
};

struct ProduceResult {
    bool acked = false;
    bool duplicate = false;
    Offset offset = -1;
    int attempts = 0;
    std::string error;
};

inline u64 record_size(const Record& record) {
    return 24 + record.key.size() + record.value.size();
}

}  // namespace archdesign
