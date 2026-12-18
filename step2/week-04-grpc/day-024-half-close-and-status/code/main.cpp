#include "half_close_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "half-close-drain") {
            return runClientHalfCloseDrainScenario();
        }
        if (mode == "trailers-only") {
            return runTrailersOnlyRejectionScenario();
        }
        if (mode == "early-finish") {
            return runEarlyServerFinishScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [half-close-drain|trailers-only|early-finish|all]\n";
    return 1;
}
