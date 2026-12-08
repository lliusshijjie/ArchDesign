#include "framing_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <exception>
#include <thread>

#include "examples/asio/chat/codec.h"  // 上游 LengthHeaderCodec，原样使用
#include "muduo/net/EventLoop.h"
#include "muduo/net/TcpServer.h"

using namespace muduo;
using namespace muduo::net;

void Probe::addRead(ReadRecord r) {
    { std::lock_guard lk(mu_); reads_.push_back(std::move(r)); }
    cv_.notify_all();
}
void Probe::markClosed() {
    { std::lock_guard lk(mu_); closed_ = true; }
    cv_.notify_all();
}
bool Probe::waitReads(size_t n, int ms) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return reads_.size() >= n; });
}
bool Probe::waitClosed(int ms) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return closed_; });
}
std::vector<ReadRecord> Probe::reads() const {
    std::lock_guard lk(mu_);
    return reads_;
}

namespace {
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

void runFramedServer(Probe& probe, const std::function<void(int)>& driver) {
    const int port = pickFreePort();
    EventLoop loop;
    std::thread client;
    std::exception_ptr failure;  // driver 线程里的断言失败，带回主线程
    {
        TcpServer server(&loop, InetAddress(static_cast<uint16_t>(port), true), "framing");
        ReadRecord current;
        LengthHeaderCodec codec([&current](const TcpConnectionPtr&, const string& msg, Timestamp) {
            current.frames.emplace_back(msg.data(), msg.size());
        });
        server.setConnectionCallback([&probe](const TcpConnectionPtr& c) {
            if (!c->connected()) probe.markClosed();
        });
        server.setMessageCallback([&](const TcpConnectionPtr& c, Buffer* buf, Timestamp t) {
            current = ReadRecord{};
            current.before = buf->readableBytes();
            codec.onMessage(c, buf, t);  // 上游解析循环
            current.after = buf->readableBytes();
            probe.addRead(current);
        });
        server.start();
        client = std::thread([&] {
            try { driver(port); } catch (...) { failure = std::current_exception(); }
            loop.quit();
        });
        loop.loop();
        client.join();
    }
    if (failure) std::rethrow_exception(failure);
}
