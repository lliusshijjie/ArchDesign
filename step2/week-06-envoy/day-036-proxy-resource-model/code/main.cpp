#include "model_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "full-chain-trace") {
            return runFullChainTraceScenario();
        }
        if (mode == "vhost-and-prefix-match") {
            return runVhostAndPrefixMatchScenario();
        }
        if (mode == "missing-resource-and-unhealthy") {
            return runMissingResourceAndUnhealthyScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [full-chain-trace|vhost-and-prefix-match|missing-resource-and-unhealthy|all]\n";
    return 1;
}
