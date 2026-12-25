// common.hpp
//
// Day 53 分片与再平衡核心类型与哈希辅助。

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace archdesign {

using SlotId = std::uint32_t;

inline std::uint64_t hash64(std::string_view input) {
    // FNV-1a + SplitMix64 finalizer 确保低位与高位均匀分布。
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : input) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    h *= 0x94d049bb133111ebULL;
    h ^= h >> 31;
    return h;
}

// Redis Hash Tag：{tag} 内的子串作为路由键；空 `{}` 或无匹配 `}` 时回退整键。
inline std::string_view extract_hash_tag(std::string_view key) {
    const std::size_t open = key.find('{');
    if (open == std::string_view::npos) {
        return key;
    }
    const std::size_t close = key.find('}', open + 1);
    if (close == std::string_view::npos || close == open + 1) {
        return key;
    }
    return key.substr(open + 1, close - open - 1);
}

struct MigrationPlanItem {
    SlotId slot = 0;
    std::string from_node;
    std::string to_node;
};

}  // namespace archdesign
