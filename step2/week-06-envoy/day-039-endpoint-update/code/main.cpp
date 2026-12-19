#include "lb_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "remove-endpoint-drain") {
            return runRemoveEndpointDrainScenario();
        }
        if (mode == "weighted-round-robin") {
            return runWeightedRoundRobinScenario();
        }
        if (mode == "least-request-skew") {
            return runLeastRequestSkewScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [remove-endpoint-drain|weighted-round-robin|least-request-skew|all]\n";
    return 1;
}
