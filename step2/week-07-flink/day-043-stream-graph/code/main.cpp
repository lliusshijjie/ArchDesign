#include "graph_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "chaining") {
            return runOperatorChainingScenario();
        }
        if (mode == "key-routing") {
            return runKeyGroupRoutingScenario();
        }
        if (mode == "rescale-rebalance") {
            return runRescaleAndRebalanceScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0] << " [chaining|key-routing|rescale-rebalance|all]\n";
    return 1;
}
