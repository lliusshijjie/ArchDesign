#include "deadline_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "timeout-header") {
            return runTimeoutEncodingAndShortCircuitScenario();
        }
        if (mode == "deadline-propagation") {
            return runMultihopDeadlinePropagationScenario();
        }
        if (mode == "cancel-propagation") {
            return runExplicitCancelAndCleanupScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [timeout-header|deadline-propagation|cancel-propagation|all]\n";
    return 1;
}
