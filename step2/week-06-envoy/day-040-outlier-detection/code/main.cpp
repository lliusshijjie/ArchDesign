#include "outlier_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "eject-recover") {
            return runConsecutive5xxEjectAndRecoverScenario();
        }
        if (mode == "re-eject-backoff") {
            return runExponentialBackoffReEjectScenario();
        }
        if (mode == "max-ejection-panic") {
            return runMaxEjectionPercentAndPanicScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [eject-recover|re-eject-backoff|max-ejection-panic|all]\n";
    return 1;
}
