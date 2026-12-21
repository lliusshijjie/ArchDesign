#include "recovery_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "at-least-once") {
            return runAtLeastOnceVsStateScenario();
        }
        if (mode == "2pc-precommit-crash") {
            return runTwoPhasePostPreCommitCrashScenario();
        }
        if (mode == "2pc-uncompleted-abort") {
            return runTwoPhaseAbortUncompletedScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [at-least-once|2pc-precommit-crash|2pc-uncompleted-abort|all]\n";
    return 1;
}
