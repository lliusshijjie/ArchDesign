#include "lab_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <thread>

#include "muduo/base/CurrentThread.h"
#include "muduo/base/Logging.h"
#include "muduo/net/EventLoop.h"
#include "muduo/net/TcpServer.h"

using namespace muduo;
using namespace muduo::net;

namespace {

Recorder* g_rec = nullptr;

// Logger 输出函数在写日志的线程里被同步调用。TcpServer::newConnection 会打一行
// "new connection [<name>]"，正好落在 accept 所在线程，借它记录 accept 线程，不改上游。
void logSink(const char* msg, int len) {
    static const char kKey[] = "new connection [";
    std::string line(msg, static_cast<size_t>(len));
    auto p = line.find(kKey);
    if (p == std::string::npos || !g_rec) return;
    p += sizeof(kKey) - 1;
    auto q = line.find(']', p);
    g_rec->add("accept", line.substr(p, q - p), CurrentThread::tid());
}

int pickFreePort() {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t n = sizeof a;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n);
    int port = ntohs(a.sin_port);
    ::close(fd);
    return port;
}

}  // namespace

long currentTid() { return CurrentThread::tid(); }

void runServerWithDriver(const LabOptions& opt, Recorder& rec,
                         const std::function<void(int)>& driver) {
    g_rec = &rec;
    Logger::setOutput(logSink);
    const int port = pickFreePort();
    EventLoop base;
    rec.add("base-loop", "", CurrentThread::tid());  // base loop 自己
    std::thread client;
    {
        TcpServer server(&base, InetAddress(static_cast<uint16_t>(port), true), "lab");
        server.setThreadNum(opt.ioThreads);
        // 每个 I/O loop 起来时回调一次；0 线程时改在 base loop 上回调一次。
        server.setThreadInitCallback([&rec](EventLoop*) {
            rec.add("loop-start", "", CurrentThread::tid());
        });
        server.setConnectionCallback([&rec](const TcpConnectionPtr& c) {
            rec.add(c->connected() ? "established" : "closed", c->name().c_str(),
                    CurrentThread::tid());
        });
        server.setMessageCallback([&rec, &opt](const TcpConnectionPtr& c, Buffer* buf, Timestamp) {
            std::string data = buf->retrieveAllAsString();
            rec.add("message", c->name().c_str(), CurrentThread::tid());  // 先记录，再模拟长回调
            if (opt.slowMs > 0 && data.rfind("slow", 0) == 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(opt.slowMs));
            c->send(data);
        });
        server.start();
        client = std::thread([&] {
            driver(port);
            base.quit();
        });
        base.loop();
        client.join();
    }  // ~TcpServer：把每条连接的销毁投递回各自的 I/O loop，然后 ~ThreadPool join 线程
    Logger::setOutput([](const char* m, int n) { fwrite(m, 1, n, stdout); });
    g_rec = nullptr;
}
