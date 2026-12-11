#include "reload_scenarios.hpp"

#include <csignal>
#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    ::signal(SIGPIPE, SIG_IGN);
    std::cout << std::unitbuf;

    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "graceful-reload") {
        return runGracefulReloadTwoGenerations();
    }
    if (mode == "invalid-config") {
        return runInvalidConfigRollback();
    }
    if (mode == "timeout-and-respawn") {
        return runTimeoutAndCrashRespawn();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [graceful-reload|invalid-config|timeout-and-respawn|all]\n";
    return 1;
}
