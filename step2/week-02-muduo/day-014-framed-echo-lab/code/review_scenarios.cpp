#include "review_scenarios.hpp"

#include <csignal>
#include <iostream>

bool run_review_scenario(std::string_view name) {
    ::signal(SIGPIPE, SIG_IGN);
    if (name == "framing") {
        return framed_echo::review::scenario_framing();
    }
    if (name == "slow-isolation") {
        return framed_echo::review::scenario_slow_isolation();
    }
    if (name == "disconnect-cleanup") {
        return framed_echo::review::scenario_disconnect_cleanup();
    }
    std::cerr << "Unknown scenario: " << name << '\n';
    return false;
}
