#include "scenarios.hpp"

#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    const std::string_view scenario = argc > 1 ? argv[1] : "all";
    if (argc > 2) {
        std::cerr << "usage: vector_search_lab [all|baseline|budget|filter]\n";
        return 2;
    }
    if (scenario == "all") {
        return run_baseline() && run_budget_regression() && run_filter_regression() ? 0 : 1;
    }
    if (scenario == "baseline") {
        return run_baseline() ? 0 : 1;
    }
    if (scenario == "budget") {
        return run_budget_regression() ? 0 : 1;
    }
    if (scenario == "filter") {
        return run_filter_regression() ? 0 : 1;
    }
    std::cerr << "usage: vector_search_lab [all|baseline|budget|filter]\n";
    return 2;
}
