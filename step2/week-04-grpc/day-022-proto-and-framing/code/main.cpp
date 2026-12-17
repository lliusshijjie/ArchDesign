#include "framing_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "split-data") {
            return runSplitAcrossDataFramesScenario();
        }
        if (mode == "coalesced-streams") {
            return runCoalescedAndInterleavedStreamsScenario();
        }
        if (mode == "limits-and-errors") {
            return runLimitsCompressionAndTruncationScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [split-data|coalesced-streams|limits-and-errors|all]\n";
    return 1;
}
