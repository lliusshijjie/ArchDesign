#include "flow_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "fast-vs-slow") {
            return runFastVsSlowReaderScenario();
        }
        if (mode == "multiplex-window") {
            return runMultiplexedWindowScenario();
        }
        if (mode == "window-errors") {
            return runWindowThresholdAndErrorsScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [fast-vs-slow|multiplex-window|window-errors|all]\n";
    return 1;
}
