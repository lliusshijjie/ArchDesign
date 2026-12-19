#include "review_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "valid-warming") {
            return runValidUpdateAndWarmingScenario();
        }
        if (mode == "bad-config-nack") {
            return runBadConfigNackIsolationScenario();
        }
        if (mode == "drain-and-outlier") {
            return runEndpointDrainAndOutlierScenario();
        }
        if (mode == "overload-recovery") {
            return runOverloadShedAndRecoveryScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [valid-warming|bad-config-nack|drain-and-outlier|overload-recovery|all]\n";
    return 1;
}
