#include "unaligned_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "aligned-vs-unaligned") {
            return runAlignedVsUnalignedTradeoffScenario();
        }
        if (mode == "inflight-recovery") {
            return runInflightChannelRecoveryScenario();
        }
        if (mode == "timeout-fallback") {
            return runAlignedTimeoutFallbackScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [aligned-vs-unaligned|inflight-recovery|timeout-fallback|all]\n";
    return 1;
}
