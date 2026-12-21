#include "discovery_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "start-order") {
            return runStartOrderScenario();
        }
        if (mode == "match-matrix") {
            return runMatchConditionsMatrixScenario();
        }
        if (mode == "leave-unmatch") {
            return runParticipantLeaveUnmatchScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0] << " [start-order|match-matrix|leave-unmatch|all]\n";
    return 1;
}
