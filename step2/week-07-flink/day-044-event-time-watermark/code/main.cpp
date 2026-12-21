#include "watermark_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "out-of-order") {
            return runOutOfOrderWindowScenario();
        }
        if (mode == "lateness-side-output") {
            return runAllowedLatenessSideOutputScenario();
        }
        if (mode == "multi-channel-idle") {
            return runMultiChannelIdleWatermarkScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0] << " [out-of-order|lateness-side-output|multi-channel-idle|all]\n";
    return 1;
}
