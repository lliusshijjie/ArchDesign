#include "review_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "zero-copy-flow") {
            return runZeroCopyFlowScenario();
        }
        if (mode == "qos-isolation") {
            return runQosMismatchIsolationScenario();
        }
        if (mode == "slow-reader-backpressure") {
            return runSlowReaderLoanBackpressureScenario();
        }
        if (mode == "publisher-crash") {
            return runPublisherCrashScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [zero-copy-flow|qos-isolation|slow-reader-backpressure|publisher-crash|all]\n";
    return 1;
}
