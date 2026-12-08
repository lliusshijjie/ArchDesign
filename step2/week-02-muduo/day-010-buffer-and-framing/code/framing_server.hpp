#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

// 服务端每次 onMessage 回调的观察记录。
struct ReadRecord {
    size_t before = 0;                // 回调开始时输入 Buffer 里的字节数
    size_t after = 0;                 // 解析器返回后仍留在 Buffer 里的字节数
    std::vector<std::string> frames;  // 本次回调交付给业务的完整消息
};

class Probe {
public:
    void addRead(ReadRecord r);
    void markClosed();
    bool waitReads(size_t n, int timeoutMs);   // 至少 n 次 onMessage
    bool waitClosed(int timeoutMs);
    std::vector<ReadRecord> reads() const;

private:
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<ReadRecord> reads_;
    bool closed_ = false;
};

// 单线程 TcpServer + 上游 LengthHeaderCodec。driver 在另一个线程里扮演客户端。
void runFramedServer(Probe& probe, const std::function<void(int port)>& driver);
