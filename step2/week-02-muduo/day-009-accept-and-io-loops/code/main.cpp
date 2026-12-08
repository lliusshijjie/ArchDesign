// Day 09 实验入口：只负责编排场景。核心逻辑在 lab_server / scenarios。
#include <cstdio>
#include <exception>

#include "scenarios.hpp"

int main() {
    try {
        scenarioOwnership(0, 3);  // 基线：单线程，accept 与 I/O 同线程
        scenarioOwnership(2, 4);  // one loop per thread：accept 在 base，I/O 交给两个线程
        scenarioBlockedLoop(0);   // 长回调的影响范围：整个服务
        scenarioBlockedLoop(2);   // 只影响同一 loop 上的连接
        scenarioBlockedLoop(4);   // 每条连接各占一个 loop，互不影响
        std::puts("ALL SCENARIOS PASSED");
    } catch (const std::exception& e) {
        std::printf("FAILED: %s\n", e.what());
        return 1;
    }
}
