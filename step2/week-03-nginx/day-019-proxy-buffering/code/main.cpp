#include "buffering_scenarios.hpp"

#include <csignal>
#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    ::signal(SIGPIPE, SIG_IGN);

    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "fast-in-memory") {
        return runFastInMemoryScenario();
    }
    if (mode == "slow-temp-spill") {
        return runSlowTempSpillScenario();
    }
    if (mode == "slow-backpressure-no-temp") {
        return runSlowBackpressureNoTempScenario();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [fast-in-memory|slow-temp-spill|slow-backpressure-no-temp|all]\n";
    return 1;
}
