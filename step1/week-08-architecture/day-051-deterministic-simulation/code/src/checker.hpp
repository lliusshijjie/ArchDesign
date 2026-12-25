// checker.hpp
//
// Day 51 单寄存器线性一致性检查器（精确回溯 + 位掩码记忆化）。

#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "common.hpp"

namespace archdesign {

struct LinearizabilityResult {
    bool ok = true;
    std::vector<int> witness_order;
    std::string reason;
};

class LinearizabilityChecker {
public:
    LinearizabilityResult check(const std::vector<OpRecord>& history,
                                int initial_value = 0) const;

private:
    struct StateKey {
        std::uint64_t mask = 0;
        int value = 0;

        bool operator==(const StateKey& other) const {
            return mask == other.mask && value == other.value;
        }
    };

    struct StateKeyHash {
        std::size_t operator()(const StateKey& k) const {
            std::size_t h1 = std::hash<std::uint64_t>{}(k.mask);
            std::size_t h2 = std::hash<int>{}(k.value);
            return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
        }
    };

    bool dfs(const std::vector<OpRecord>& ops, std::uint64_t done_mask, int current_val,
             std::unordered_set<StateKey, StateKeyHash>& visited_failed,
             std::vector<int>& order) const;
};

}  // namespace archdesign
