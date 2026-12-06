// common.hpp
//
// Day 24 的基础类型：partition、offset、generation、member id。
// 本课只模拟一个 topic 下的 N 个 partition，专注于 group/rebalance。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using i64 = std::int64_t;
using Partition = std::int32_t;
using Offset = std::int64_t;
using Generation = std::int32_t;

}  // namespace archdesign
