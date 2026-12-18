#include "quorum_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "quorum-replicate-and-confirm") {
            return runQuorumReplicateAndConfirmScenario();
        }
        if (mode == "leader-failover-no-loss") {
            return runLeaderFailoverNoLossScenario();
        }
        if (mode == "minority-blocks-writes") {
            return runMinorityBlocksWritesScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [quorum-replicate-and-confirm|leader-failover-no-loss|minority-blocks-writes|all]\n";
    return 1;
}
