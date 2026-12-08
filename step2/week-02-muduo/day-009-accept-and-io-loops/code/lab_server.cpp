#include "lab_server.hpp"

#include "io_loop.hpp"
#include "mini_tcp_server.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {

int pickFreePort() {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t n = sizeof a;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n);
    int port = ::ntohs(a.sin_port);
    ::close(fd);
    return port;
}

} // namespace

long currentTid() {
    return muduo_mini::currentLinuxTid();
}

void runServerWithDriver(const LabOptions& opt, Recorder& rec,
                         const std::function<void(int)>& driver) {
    ::signal(SIGPIPE, SIG_IGN);
    const int port = pickFreePort();
    muduo_mini::IoLoop base;
    rec.add("base-loop", "", muduo_mini::currentLinuxTid());
    std::thread client;
    {
        muduo_mini::MiniTcpServer server(&base, port, "lab");
        server.setThreadNum(opt.ioThreads);
        server.setThreadInitCallback([&rec](muduo_mini::IoLoop*) {
            rec.add("loop-start", "", muduo_mini::currentLinuxTid());
        });
        server.setAcceptCallback([&rec](const std::string& conn_name) {
            rec.add("accept", conn_name, muduo_mini::currentLinuxTid());
        });
        server.setConnectionCallback([&rec](const muduo_mini::MiniTcpConnectionPtr& c) {
            rec.add(c->connected() ? "established" : "closed", c->name(),
                    muduo_mini::currentLinuxTid());
        });
        server.setMessageCallback([&rec, &opt](const muduo_mini::MiniTcpConnectionPtr& c,
                                               std::string& data) {
            rec.add("message", c->name(), muduo_mini::currentLinuxTid());
            if (opt.slowMs > 0 && data.rfind("slow", 0) == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(opt.slowMs));
            }
            c->send(data);
        });
        server.start();
        client = std::thread([&] {
            driver(port);
            base.quit();
        });
        base.loop();
        client.join();
    }
}
