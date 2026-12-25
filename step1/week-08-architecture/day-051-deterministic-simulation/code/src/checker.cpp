// checker.cpp
//
// Day 51 单寄存器线性一致性检查器实现。

#include "checker.hpp"

#include <algorithm>
#include <limits>

namespace archdesign {

LinearizabilityResult LinearizabilityChecker::check(const std::vector<OpRecord>& history,
                                                    int initial_value) const {
    if (history.empty()) {
        return {true, {}, ""};
    }
    if (history.size() > 62) {
        return {false, {}, "history too large for exact bitmask checker (max 62 ops)"};
    }

    std::vector<OpRecord> ops = history;
    std::sort(ops.begin(), ops.end(), [](const OpRecord& a, const OpRecord& b) {
        if (a.end_ms != b.end_ms) return a.end_ms < b.end_ms;
        return a.start_ms < b.start_ms;
    });

    std::unordered_set<StateKey, StateKeyHash> visited_failed;
    std::vector<int> order;
    order.reserve(ops.size());

    if (dfs(ops, 0, initial_value, visited_failed, order)) {
        return {true, std::move(order), ""};
    }
    return {false, {}, "no valid linearization order satisfies real-time and register semantics"};
}

bool LinearizabilityChecker::dfs(const std::vector<OpRecord>& ops, std::uint64_t done_mask,
                                 int current_val,
                                 std::unordered_set<StateKey, StateKeyHash>& visited_failed,
                                 std::vector<int>& order) const {
    const std::size_t n = ops.size();
    const std::uint64_t all_mask = (n == 64) ? ~std::uint64_t{0} : ((std::uint64_t{1} << n) - 1ULL);
    if (done_mask == all_mask) {
        return true;
    }

    const StateKey key{done_mask, current_val};
    if (visited_failed.count(key) > 0) {
        return false;
    }

    // 实时约束：下一个线性化操作的 start_ms 必须 <= 所有未完成操作中的最小 end_ms。
    Ms min_pending_end = std::numeric_limits<Ms>::max();
    for (std::size_t i = 0; i < n; ++i) {
        if ((done_mask & (std::uint64_t{1} << i)) == 0) {
            if (ops[i].end_ms < min_pending_end) {
                min_pending_end = ops[i].end_ms;
            }
        }
    }

    for (std::size_t i = 0; i < n; ++i) {
        const std::uint64_t bit = std::uint64_t{1} << i;
        if ((done_mask & bit) != 0) {
            continue;
        }
        const auto& op = ops[i];
        if (op.start_ms > min_pending_end) {
            continue;
        }
        if (op.kind == OpKind::Read && op.read_val != current_val) {
            continue;
        }

        const int next_val = (op.kind == OpKind::Write) ? op.write_val : current_val;
        order.push_back(op.id);
        if (dfs(ops, done_mask | bit, next_val, visited_failed, order)) {
            return true;
        }
        order.pop_back();
    }

    visited_failed.insert(key);
    return false;
}

}  // namespace archdesign
