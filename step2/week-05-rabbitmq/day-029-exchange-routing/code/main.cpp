#include "routing_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "direct-vs-topic") {
            return runDirectVsTopicScenario();
        }
        if (mode == "dedup-and-wildcards") {
            return runDedupAndWildcardsScenario();
        }
        if (mode == "unroutable-fallback") {
            return runUnroutableFallbackScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [direct-vs-topic|dedup-and-wildcards|unroutable-fallback|all]\n";
    return 1;
}
