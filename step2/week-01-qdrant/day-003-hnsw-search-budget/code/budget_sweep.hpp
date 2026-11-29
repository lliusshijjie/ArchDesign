#pragma once

#include <array>
#include <cstddef>
#include <vector>

inline constexpr std::size_t result_count = 3;

struct Summary {
    std::size_t queries;
    std::size_t matched;
    std::size_t total_scores;
    std::size_t p95_scores;

    double recall() const;
    double mean_scores() const;
    bool operator==(const Summary&) const = default;
};

struct BudgetRow {
    std::size_t requested_ef;
    std::size_t width;
    Summary overall;
    std::array<Summary, 3> by_group;
};

struct Sweep {
    std::size_t exact_scores_per_query;
    std::vector<BudgetRow> rows;
};

Sweep run_sweep();
