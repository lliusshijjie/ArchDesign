#include "bidi_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "ownership-trace") {
            return runBidiOwnershipTraceScenario();
        }
        if (mode == "client-hold") {
            return runClientHoldAndAsyncProducerScenario();
        }
        if (mode == "violation-guard") {
            return runViolationGuardAndSafeTeardownScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [ownership-trace|client-hold|violation-guard|all]\n";
    return 1;
}
