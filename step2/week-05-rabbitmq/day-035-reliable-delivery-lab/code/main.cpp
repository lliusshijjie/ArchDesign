#include "lab_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    try {
        if (mode == "healthy-e2e-pipeline") {
            return runHealthyE2ePipelineScenario();
        }
        if (mode == "publisher-disconnect-indoubt-idempotent") {
            return runPublisherDisconnectIndoubtIdempotentScenario();
        }
        if (mode == "consumer-crash-and-leader-failover") {
            return runConsumerCrashAndLeaderFailoverScenario();
        }
        if (mode == "poison-dlq-and-slow-consumer-isolation") {
            return runPoisonDlqAndSlowConsumerIsolationScenario();
        }
        if (mode == "all") {
            return runAllScenarios();
        }
    } catch (const std::exception& ex) {
        std::cerr << "FAILED: " << ex.what() << "\n";
        return 1;
    }

    std::cerr << "Usage: " << argv[0]
              << " [healthy-e2e-pipeline|publisher-disconnect-indoubt-idempotent|consumer-crash-and-leader-failover|poison-dlq-and-slow-consumer-isolation|all]\n";
    return 1;
}
