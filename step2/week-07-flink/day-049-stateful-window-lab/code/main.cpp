#include "review_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "out-of-order") {
            return runOutOfOrderWindowBaselineScenario();
        }
        if (mode == "crash-recover") {
            return runCrashAndRecoverE2EScenario();
        }
        if (mode == "slow-unaligned") {
            return runSlowInputUnalignedCpScenario();
        }
        if (mode == "precommit-crash") {
            return runPostPreCommitCrashRecoveryScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [out-of-order|crash-recover|slow-unaligned|precommit-crash|all]\n";
    return 1;
}
