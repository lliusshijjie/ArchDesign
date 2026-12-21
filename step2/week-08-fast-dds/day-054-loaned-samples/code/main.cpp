#include "loan_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "lifecycle-refcount") {
            return runSlotLifecycleAndRefcountScenario();
        }
        if (mode == "delayed-return") {
            return runDelayedReturnPoolExhaustionScenario();
        }
        if (mode == "discard-and-reuse") {
            return runDiscardLoanAndReuseScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [lifecycle-refcount|delayed-return|discard-and-reuse|all]\n";
    return 1;
}
