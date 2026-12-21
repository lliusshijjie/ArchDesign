#include "transport_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "copy-compare") {
            return runCopyCountComparisonScenario();
        }
        if (mode == "shm-ring") {
            return runShmRingDeliveryScenario();
        }
        if (mode == "zero-copy-addr") {
            return runDataSharingZeroCopyAddressScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0] << " [copy-compare|shm-ring|zero-copy-addr|all]\n";
    return 1;
}
