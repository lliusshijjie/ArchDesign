#include "ack_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "auto-vs-manual-ack") {
            return runAutoVsManualAckScenario();
        }
        if (mode == "crash-after-write-before-ack") {
            return runCrashAfterWriteBeforeAckScenario();
        }
        if (mode == "nack-requeue-vs-discard") {
            return runNackRequeueVsDiscardScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [auto-vs-manual-ack|crash-after-write-before-ack|nack-requeue-vs-discard|all]\n";
    return 1;
}
