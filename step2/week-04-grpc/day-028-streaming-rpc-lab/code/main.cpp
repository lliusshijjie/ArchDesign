#include "review_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "half-close-healthy") {
            return runFramedHalfCloseHealthyScenario();
        }
        if (mode == "slow-reader-isolation") {
            return runSlowReaderIsolationScenario();
        }
        if (mode == "deadline-and-cancel") {
            return runDeadlineAndCancelScenario();
        }
        if (mode == "retry-commit") {
            return runRetryCommitIntegrationScenario();
        }
        if (mode == "cancel-window") {
            return runCancelWindowRecoveryScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [half-close-healthy|slow-reader-isolation|deadline-and-cancel|retry-commit|cancel-window|all]\n";
    return 1;
}
