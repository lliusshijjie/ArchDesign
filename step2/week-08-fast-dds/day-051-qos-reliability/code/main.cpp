#include "qos_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "rxo-compat") {
            return runRxoQosCompatibilityScenario();
        }
        if (mode == "loss-compare") {
            return runBestEffortVsReliableLossScenario();
        }
        if (mode == "transient-local") {
            return runTransientLocalLateJoinerScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0] << " [rxo-compat|loss-compare|transient-local|all]\n";
    return 1;
}
