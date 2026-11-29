#include "budget_sweep.hpp"

#include <algorithm>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

void print_sweep(const Sweep& sweep) {
    std::cout << "exact baseline: Recall@" << result_count << "=1, scores/query="
              << sweep.exact_scores_per_query << '\n';
    std::cout << "ef,width,recall,near,middle,far,mean_scores,p95_scores\n";
    for (const auto& row : sweep.rows) {
        std::cout << row.requested_ef << ',' << row.width << ',' << std::fixed
                  << std::setprecision(4) << row.overall.recall();
        for (const auto& group : row.by_group) {
            std::cout << ',' << group.recall();
        }
        std::cout << ',' << std::setprecision(2) << row.overall.mean_scores()
                  << ',' << row.overall.p95_scores << '\n';
    }
}

const BudgetRow& by_ef(const Sweep& sweep, std::size_t ef) {
    const auto row = std::ranges::find(sweep.rows, ef, &BudgetRow::requested_ef);
    if (row == sweep.rows.end()) {
        throw std::logic_error("Requested ef is absent from the sweep");
    }
    return *row;
}

bool check_floor(const Sweep& sweep) {
    const auto& narrow = by_ef(sweep, 1);
    const auto& floor = by_ef(sweep, result_count);
    return narrow.width == result_count && narrow.width == floor.width &&
           narrow.overall == floor.overall && narrow.by_group == floor.by_group;
}

bool check_groups(const Sweep& sweep) {
    const auto& row = by_ef(sweep, 10);
    return row.overall.queries == 18 && row.overall.matched == 39 &&
           row.by_group[0].matched == 18 && row.by_group[1].matched == 18 && row.by_group[2].matched == 3;
}

bool check_plateau(const Sweep& sweep) {
    const auto& first = by_ef(sweep, 12).overall;
    const auto& large = by_ef(sweep, 24).overall;
    return first.matched == 54 && large.matched == first.matched && first.total_scores == 372 &&
           large.total_scores == large.queries * sweep.exact_scores_per_query && first.p95_scores == 28 &&
           first.total_scores < large.total_scores;
}

} // namespace

int main(int argc, char** argv) {
    const auto sweep = run_sweep();
    print_sweep(sweep);
    if (argc == 1) {
        return 0;
    }

    const std::string_view option{argv[1]};
    if (option == "--check-floor" && check_floor(sweep)) {
        return 0;
    }
    if (option == "--check-groups" && check_groups(sweep)) {
        return 0;
    }
    if (option == "--check-plateau" && check_plateau(sweep)) {
        return 0;
    }
    std::cerr << "Budget check failed or unknown option: " << option << '\n';
    return 1;
}
