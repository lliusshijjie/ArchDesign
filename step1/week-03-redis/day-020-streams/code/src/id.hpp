// id.hpp
//
// Redis Stream 的 ID 是 128 位逻辑时间：<milliseconds>-<sequence>。
// 它不是数组下标；比较、递增、XADD 的“必须大于最后一条”都依赖这个顺序。

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace archdesign {

struct Id {
    std::uint64_t ms = 0;
    std::uint64_t seq = 0;
};

bool operator<(const Id& a, const Id& b);
bool operator==(const Id& a, const Id& b);
bool operator!=(const Id& a, const Id& b);
bool operator<=(const Id& a, const Id& b);

std::string id_to_string(const Id& id);
std::optional<Id> parse_id(std::string_view text);
Id next_id(const Id& id);

}  // namespace archdesign
