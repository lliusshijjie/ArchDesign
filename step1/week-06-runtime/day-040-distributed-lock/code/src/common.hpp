// common.hpp
//
// 分布式锁、租约与 fencing token 的最小类型定义。

#pragma once

#include <cstdint>
#include <string>

namespace archdesign {

using Ms = std::int64_t;
using FencingToken = std::uint64_t;
using LeaseId = std::uint64_t;

struct LockResult {
    bool acquired = false;
    std::string owner;
    LeaseId lease_id = 0;
    FencingToken fencing_token = 0;
    Ms validity_ms = 0;
};

enum class WriteStatus {
    Ok,
    StaleToken
};

}  // namespace archdesign
