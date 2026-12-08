#pragma once
#include <functional>

#include "recorder.hpp"

// 把真实的 muduo::net::TcpServer 包一层：回显，并把线程信息写进 Recorder。
// 用 base loop 所在线程（调用者）运行 loop，ioThreads 对应 TcpServer::setThreadNum。
struct LabOptions {
    int ioThreads = 0;
    int slowMs = 0;  // 载荷以 "slow" 开头时，回调里睡这么久，模拟长回调
};

// 在调用线程创建 EventLoop 和 TcpServer，另起 client 线程执行 driver(port)，
// driver 返回后退出 loop。返回时 server 已析构、所有 I/O 线程已 join。
void runServerWithDriver(const LabOptions& opt, Recorder& rec,
                         const std::function<void(int port)>& driver);

long currentTid();  // muduo::CurrentThread::tid()
