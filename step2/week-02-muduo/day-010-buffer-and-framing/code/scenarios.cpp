#include "scenarios.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "client.hpp"
#include "framing_server.hpp"
#include "muduo/net/Buffer.h"

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("CHECK FAILED: " + what);
}

// 发送一段字节，并等服务端多完成一次 onMessage，保证“每段单独一次回调”。
void sendAndWait(LabClient& c, Probe& p, size_t& reads, const std::string& bytes) {
    c.sendRaw(bytes);
    check(p.waitReads(++reads, 3000), "服务端应收到这段字节");
}

void printReads(const std::vector<ReadRecord>& rs) {
    std::printf("%-6s %-8s %-8s %s\n", "read#", "before", "after", "frames");
    for (size_t i = 0; i < rs.size(); ++i) {
        std::string f;
        for (auto& m : rs[i].frames) f += (f.empty() ? "" : ",") + ("\"" + m + "\"");
        std::printf("%-6zu %-8zu %-8zu [%s]\n", i + 1, rs[i].before, rs[i].after, f.c_str());
    }
}

}  // namespace

void scenarioReadFd() {
    using muduo::net::Buffer;
    std::fflush(stdout);
    std::puts("== Buffer::readFd ==");
    int sv[2];
    check(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0, "socketpair");

    Buffer small(16);  // 只有 16 字节可写空间
    const std::string a(10, 'a');
    ::write(sv[1], a.data(), a.size());
    int err = 0;
    ssize_t n = small.readFd(sv[0], &err);
    std::printf("可写 16，到达 10：读到 %zd，Buffer 可读 %zu，可写 %zu\n", n, small.readableBytes(),
                small.writableBytes());
    check(n == 10 && small.readableBytes() == 10 && small.writableBytes() == 6, "空间够：直接进 Buffer");

    const std::string b(3000, 'b');
    ::write(sv[1], b.data(), b.size());
    n = small.readFd(sv[0], &err);  // 可写只剩 6，其余落到栈上 extrabuf，再 append
    std::printf("可写 6，再到达 3000：读到 %zd，Buffer 可读 %zu\n", n, small.readableBytes());
    check(n == 3000 && small.readableBytes() == 3010, "空间不够：extrabuf 补读并扩容");
    check(small.retrieveAllAsString() == a + b, "字节顺序和内容不变");

    small.append("PAYLOAD", 7);
    const uint32_t be = htonl(7);
    small.prepend(&be, 4);  // 预留的 8 字节头部空间，无需搬移
    std::printf("append 7 字节后 prepend 4 字节头：可读 %zu，peekInt32 = %d\n", small.readableBytes(),
                small.peekInt32());
    check(small.readableBytes() == 11 && small.peekInt32() == 7, "prepend 写长度头");
    ::close(sv[0]);
    ::close(sv[1]);
    std::puts("OK\n");
}

void scenarioSplitHeader() {
    std::fflush(stdout);
    std::puts("== 拆开的帧头：2 + 2 字节，再发负载 ==");
    Probe p;
    runFramedServer(p, [&](int port) {
        LabClient c(port);
        size_t reads = 0;
        const std::string f = LabClient::frame("hello");
        sendAndWait(c, p, reads, f.substr(0, 2));
        sendAndWait(c, p, reads, f.substr(2, 2));
        sendAndWait(c, p, reads, f.substr(4));
    });
    auto rs = p.reads();
    printReads(rs);
    check(rs.size() == 3, "三次回调");
    check(rs[0].frames.empty() && rs[0].after == 2, "2 字节不足一个头，留在 Buffer");
    check(rs[1].frames.empty() && rs[1].after == 4, "头齐了但负载未到，仍不消费");
    check(rs[2].frames == std::vector<std::string>{"hello"} && rs[2].after == 0, "负载到齐才交付");
    std::puts("OK\n");
}

void scenarioSplitPayload() {
    std::fflush(stdout);
    std::puts("== 拆开的负载：先发 头+3 字节，再发剩余 ==");
    Probe p;
    runFramedServer(p, [&](int port) {
        LabClient c(port);
        size_t reads = 0;
        const std::string f = LabClient::frame("0123456789");
        sendAndWait(c, p, reads, f.substr(0, 7));
        sendAndWait(c, p, reads, f.substr(7));
    });
    auto rs = p.reads();
    printReads(rs);
    check(rs.size() == 2, "两次回调");
    check(rs[0].frames.empty() && rs[0].after == 7, "半帧不消费，头也留着");
    check(rs[1].before == 14 && rs[1].frames.size() == 1 && rs[1].after == 0,
          "第二次回调时 Buffer 里是 7 旧 + 7 新 = 14 字节");
    std::puts("OK\n");
}

void scenarioCoalesced() {
    std::fflush(stdout);
    std::puts("== 连续多帧：一次发 2 帧 + 半个第 3 帧，再补齐 ==");
    Probe p;
    runFramedServer(p, [&](int port) {
        LabClient c(port);
        size_t reads = 0;
        const std::string f3 = LabClient::frame("third");
        sendAndWait(c, p, reads,
                    LabClient::frame("one") + LabClient::frame("two") + f3.substr(0, 6));
        sendAndWait(c, p, reads, f3.substr(6));
    });
    auto rs = p.reads();
    printReads(rs);
    check(rs.size() == 2, "两次回调");
    check((rs[0].frames == std::vector<std::string>{"one", "two"}) && rs[0].after == 6,
          "一次回调里按序交付 2 帧，半帧留 6 字节");
    check((rs[1].frames == std::vector<std::string>{"third"}) && rs[1].after == 0, "补齐后交付第 3 帧");
    std::puts("OK\n");
}

void scenarioBadLength() {
    std::fflush(stdout);
    std::puts("== 非法长度：声明 70000 字节（上限 65536） ==");
    Probe p;
    bool eof = false;
    runFramedServer(p, [&](int port) {
        {
            LabClient c(port);
            size_t reads = 0;
            sendAndWait(c, p, reads, LabClient::header(70000) + "xx");
            eof = c.waitEof(2000);  // shutdown() 只关服务端的写端
        }  // 客户端 close 之后，服务端才读到 EOF 并清理连接
        check(p.waitClosed(2000), "客户端关闭后服务端应观察到连接关闭");
    });
    auto rs = p.reads();
    printReads(rs);
    std::printf("客户端读到 EOF: %s\n", eof ? "是" : "否");
    check(eof, "服务端 shutdown() 后客户端读到 EOF");
    check(rs.size() == 1 && rs[0].frames.empty() && rs[0].after == 6,
          "坏头不被消费：6 字节仍在 Buffer（上游 FIXME: disable reading）");
    std::puts("OK\n");
}
