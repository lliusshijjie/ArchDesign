#include "barrier_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "skewed-alignment") {
            return runSkewedBarrierAlignmentScenario();
        }
        if (mode == "multi-channel-broadcast") {
            return runMultiChannelBroadcastScenario();
        }
        if (mode == "newer-supersedes") {
            return runNewerCheckpointSupersedesScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [skewed-alignment|multi-channel-broadcast|newer-supersedes|all]\n";
    return 1;
}
