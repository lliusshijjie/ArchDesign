#include "review_scenarios.hpp"

#include <csignal>
#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    ::signal(SIGPIPE, SIG_IGN);
    std::cout << std::unitbuf;

    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "reload-slow-client") {
        return runReloadUnderSlowClientScenario();
    }
    if (mode == "invalid-and-bad-upstream") {
        return runInvalidConfigAndBadUpstreamScenario();
    }
    if (mode == "shutdown-timeout") {
        return runSlowClientShutdownTimeoutScenario();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [reload-slow-client|invalid-and-bad-upstream|shutdown-timeout|all]\n";
    return 1;
}
