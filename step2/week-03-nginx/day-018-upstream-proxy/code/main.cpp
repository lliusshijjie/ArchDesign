#include "proxy_scenarios.hpp"

#include <csignal>
#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    ::signal(SIGPIPE, SIG_IGN);

    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "connect-refused") {
        return runConnectRefusedScenario();
    }
    if (mode == "header-timeout") {
        return runHeaderTimeoutScenario();
    }
    if (mode == "body-timeout") {
        return runBodyTimeoutScenario();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [connect-refused|header-timeout|body-timeout|all]\n";
    return 1;
}
