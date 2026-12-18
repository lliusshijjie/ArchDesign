#include "retry_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "header-commit") {
            return runPreVsPostHeaderCommitScenario();
        }
        if (mode == "buffer-and-pushback") {
            return runBufferOverflowAndPushbackScenario();
        }
        if (mode == "retry-throttle") {
            return runThrottleBucketProtectionScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [header-commit|buffer-and-pushback|retry-throttle|all]\n";
    return 1;
}
