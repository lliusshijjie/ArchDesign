#include "prefetch_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "prefetch-0-vs-1-vs-n") {
            return runPrefetch0Vs1VsNScenario();
        }
        if (mode == "slow-vs-fast-dispatch") {
            return runSlowVsFastDispatchScenario();
        }
        if (mode == "per-consumer-vs-channel-global") {
            return runPerConsumerVsChannelGlobalScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [prefetch-0-vs-1-vs-n|slow-vs-fast-dispatch|per-consumer-vs-channel-global|all]\n";
    return 1;
}
