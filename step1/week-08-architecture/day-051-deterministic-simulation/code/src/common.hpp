// common.hpp
//
// Day 51 确定性模拟测试核心类型。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Ms = std::int64_t;
using NodeId = int;

enum class OpKind {
    Read,
    Write
};

struct OpRecord {
    int id = 0;
    OpKind kind = OpKind::Read;
    int write_val = 0;
    int read_val = 0;
    Ms start_ms = 0;
    Ms end_ms = 0;
};

struct NetConfig {
    Ms min_delay_ms = 1;
    Ms max_delay_ms = 5;
    double drop_rate = 0.0;
    double dup_rate = 0.0;
};

enum class FailAction {
    None,
    ReturnError,
    Crash,
    Delay
};

}  // namespace archdesign
