#pragma once
#include <cstdint>
#include <string>

// 阻塞式回环客户端，仅用于驱动实验。
class LabClient {
public:
    explicit LabClient(int port);
    ~LabClient();
    LabClient(const LabClient&) = delete;
    LabClient& operator=(const LabClient&) = delete;
    void sendRaw(const std::string& bytes);
    bool waitEof(int timeoutMs);  // 对端关闭写端后 recv 返回 0
    static std::string frame(const std::string& payload);  // 4 字节大端长度 + 载荷
    static std::string header(uint32_t len);

private:
    int fd_ = -1;
};
