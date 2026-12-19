#include "overload_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "graduated-shedding") {
            return runGraduatedSheddingScenario();
        }
        if (mode == "hysteresis-recovery") {
            return runHysteresisRecoveryScenario();
        }
        if (mode == "health-bypass") {
            return runHealthBypassAndMetricsScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [graduated-shedding|hysteresis-recovery|health-bypass|all]\n";
    return 1;
}
