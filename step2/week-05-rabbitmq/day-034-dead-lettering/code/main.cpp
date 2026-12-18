#include "dlx_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "delivery-limit-poison-isolation") {
            return runDeliveryLimitPoisonIsolationScenario();
        }
        if (mode == "nack-reject-and-ttl-dlx") {
            return runNackRejectAndTtlDlxScenario();
        }
        if (mode == "x-death-history-and-dlx-loop-guard") {
            return runXDeathHistoryAndDlxLoopGuardScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [delivery-limit-poison-isolation|nack-reject-and-ttl-dlx|x-death-history-and-dlx-loop-guard|all]\n";
    return 1;
}
