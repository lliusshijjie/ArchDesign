// common.hpp
//
// 可靠投递的最小类型：消息 id、业务 key、payload。
// 传输层只保证至少一次；业务效果由 dedup/inbox 保证一次。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using i64 = std::int64_t;
using u64 = std::uint64_t;

struct Message {
    std::string id;
    std::string key;
    std::string payload;
};

struct OutboxRow {
    std::string id;
    std::string aggregate_id;
    std::string payload;
    bool published = false;
    i64 created_at_ms = 0;
};

}  // namespace archdesign
