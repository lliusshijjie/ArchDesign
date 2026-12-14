// common.hpp
//
// Day 28 Mini Broker 的基础类型：record、offset、produce result。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using i64 = std::int64_t;
using u64 = std::uint64_t;
using Offset = std::int64_t;

struct Record {
    Offset offset = -1;
    std::string key;
    std::string value;
    i64 timestamp_ms = 0;
};

inline u64 record_size(const Record& record) {
    return 24 + record.key.size() + record.value.size();
}

struct ProduceResult {
    int partition = 0;
    Offset offset = -1;
};

}  // namespace archdesign
