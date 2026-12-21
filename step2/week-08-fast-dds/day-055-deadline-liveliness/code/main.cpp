#include "status_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "stop-publish") {
            return runStopPublishingScenario();
        }
        if (mode == "process-crash") {
            return runProcessCrashScenario();
        }
        if (mode == "manual-by-topic") {
            return runManualByTopicLivelinessScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [stop-publish|process-crash|manual-by-topic|all]\n";
    return 1;
}
