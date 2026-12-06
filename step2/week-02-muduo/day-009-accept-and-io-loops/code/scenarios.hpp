#pragma once

// 每个场景失败时抛异常；成功时打印可核对的观察结果。
void scenarioOwnership(int ioThreads, int connections);  // 谁 accept、谁注册、谁收包
void scenarioBlockedLoop(int ioThreads);                 // 长回调的影响范围
