#pragma once

void scenarioReadFd();        // Buffer::readFd：空间够 / 不够时的路径
void scenarioSplitHeader();   // 帧头被拆成 2 + 2 字节
void scenarioSplitPayload();  // 负载被拆开
void scenarioCoalesced();     // 一次读到多帧 + 半帧
void scenarioBadLength();     // 非法长度