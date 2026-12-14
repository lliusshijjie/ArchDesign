#include "phase_scenarios.hpp"

#include <iostream>
#include <string>

int main(int argc, char* argv[])
{
    const std::string mode = (argc > 1) ? argv[1] : "all";
    if (mode == "yield-and-resume") {
        return runYieldAndResumeScenario();
    }
    if (mode == "satisfy-any-vs-all") {
        return runSatisfyAnyVsAllScenario();
    }
    if (mode == "rewrite-jump-and-error-finalize") {
        return runRewriteJumpAndErrorFinalizeScenario();
    }
    if (mode == "all") {
        return runAllScenarios();
    }

    std::cerr << "Usage: " << argv[0]
              << " [yield-and-resume|satisfy-any-vs-all|rewrite-jump-and-error-finalize|all]\n";
    return 1;
}
