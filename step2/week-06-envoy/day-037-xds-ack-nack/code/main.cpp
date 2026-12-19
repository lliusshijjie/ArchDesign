#include "xds_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "ack-nack-lkg") {
            return runAckThenNackPreservesLkgScenario();
        }
        if (mode == "stale-nonce") {
            return runStaleNonceIgnoredScenario();
        }
        if (mode == "recover-after-nack") {
            return runRecoveryAfterBadVersionScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [ack-nack-lkg|stale-nonce|recover-after-nack|all]\n";
    return 1;
}
