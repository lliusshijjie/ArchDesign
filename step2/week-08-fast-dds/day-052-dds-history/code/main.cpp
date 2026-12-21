#include "history_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "keep-last-eviction") {
            return runKeepLastDepthEvictionScenario();
        }
        if (mode == "keep-all-limit") {
            return runKeepAllResourceLimitScenario();
        }
        if (mode == "slow-reader-retention") {
            return runSlowReaderCacheRetentionScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [keep-last-eviction|keep-all-limit|slow-reader-retention|all]\n";
    return 1;
}
