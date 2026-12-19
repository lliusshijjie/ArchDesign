#include "warming_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "listener-warming") {
            return runListenerWarmingWaitsRdsScenario();
        }
        if (mode == "cluster-warming") {
            return runClusterWarmingWaitsEdsScenario();
        }
        if (mode == "warming-timeout") {
            return runWarmingTimeoutKeepsActiveScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [listener-warming|cluster-warming|warming-timeout|all]\n";
    return 1;
}
