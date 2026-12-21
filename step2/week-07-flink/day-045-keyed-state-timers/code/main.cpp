#include "state_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "key-isolation") {
            return runKeyedStateIsolationScenario();
        }
        if (mode == "timer-dedup") {
            return runTimerDedupAndCancelScenario();
        }
        if (mode == "snapshot-proc-timer") {
            return runSnapshotAndProcTimerScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0] << " [key-isolation|timer-dedup|snapshot-proc-timer|all]\n";
    return 1;
}
