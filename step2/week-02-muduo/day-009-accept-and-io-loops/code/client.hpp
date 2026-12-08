#pragma once
#include <chrono>
#include <string>

// 阻塞式回环客户端，仅用于驱动实验。
class LabClient {
public:
    explicit LabClient(int port);
    ~LabClient();
    LabClient(const LabClient&) = delete;
    LabClient& operator=(const LabClient&) = delete;
    void send(const std::string& s);
    // 读满 n 字节，返回 send 之后经过的毫秒数；超时抛异常。
    double recvExactly(size_t n, const std::string& expect);

private:
    int fd_ = -1;
    std::chrono::steady_clock::time_point sentAt_;
};
