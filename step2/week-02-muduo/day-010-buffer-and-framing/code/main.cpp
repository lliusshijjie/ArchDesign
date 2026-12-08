// Day 10 实验入口：只负责编排场景。
#include <cstdio>
#include <exception>

#include "scenarios.hpp"

int main() {
    try {
        scenarioReadFd();
        scenarioSplitHeader();
        scenarioSplitPayload();
        scenarioCoalesced();
        scenarioBadLength();
        std::puts("ALL SCENARIOS PASSED");
    } catch (const std::exception& e) {
        std::fflush(stdout);
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
    return 0;
}
