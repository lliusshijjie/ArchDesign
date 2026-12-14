#include "pool_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "small-large-advance") {
        return runSmallLargeAndAdvanceScenario();
    }
    if (mode == "cleanup-lifo-fd") {
        return runCleanupLifoAndFdScenario();
    }
    if (mode == "abort-and-reset") {
        return runAbortAndResetScenario();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [small-large-advance|cleanup-lifo-fd|abort-and-reset|all]\n";
    return 1;
}
