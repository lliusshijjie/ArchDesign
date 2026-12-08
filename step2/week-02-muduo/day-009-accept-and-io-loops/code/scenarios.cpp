#include "scenarios.hpp"

#include <algorithm>
#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "client.hpp"
#include "lab_server.hpp"
#include "recorder.hpp"

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("CHECK FAILED: " + what);
}

long only(const std::vector<long>& v, const std::string& what) {
    check(v.size() == 1, what + " 应只出现在一个线程");
    return v[0];
}

// 本次运行里的角色：base loop 线程、I/O loop 线程集合。
struct Roles {
    long base = 0;
    std::vector<long> io;  // 按 loop-start 的先后顺序
};

Roles rolesOf(const Recorder& rec) {
    Roles r;
    for (const auto& e : rec.snapshot()) {
        if (e.kind == "base-loop") r.base = e.tid;
        if (e.kind == "loop-start") r.io.push_back(e.tid);
    }
    return r;
}

// 连接名为 lab-<ip:port>#<序号>，用序号从快照里找到完整名字。
std::string connName(const Recorder& rec, int index) {
    const std::string suffix = "#" + std::to_string(index);
    for (const auto& e : rec.snapshot())
        if (e.kind == "accept" && e.conn.size() >= suffix.size() &&
            e.conn.compare(e.conn.size() - suffix.size(), suffix.size(), suffix) == 0)
            return e.conn;
    throw std::runtime_error("找不到连接 " + suffix);
}

}  // namespace

void scenarioOwnership(int ioThreads, int connections) {
    Recorder rec;
    LabOptions opt;
    opt.ioThreads = ioThreads;
    runServerWithDriver(opt, rec, [&](int port) {
        for (int i = 0; i < connections; ++i) {
            LabClient c(port);
            for (int round = 0; round < 2; ++round) {  // 同一连接发两次，看收包线程是否固定
                std::string msg = "ping-" + std::to_string(i) + "-" + std::to_string(round);
                c.send(msg);
                c.recvExactly(msg.size(), msg);
            }
        }
        check(rec.waitCount("closed", static_cast<size_t>(connections), std::chrono::seconds(3)),
              "所有连接应收到断开回调");
    });

    Roles roles = rolesOf(rec);
    std::printf("== I/O 线程数 = %d, 连接数 = %d ==\n", ioThreads, connections);
    std::printf("base loop 线程 = T0；I/O loop 线程 =");
    auto label = [&](long tid) {
        if (tid == roles.base) return std::string("T0");
        for (size_t i = 0; i < roles.io.size(); ++i)
            if (roles.io[i] == tid) return "IO" + std::to_string(i + 1);
        return std::string("?");
    };
    if (ioThreads == 0) std::printf(" (无，I/O 也在 T0)");
    for (size_t i = 0; i < roles.io.size() && ioThreads > 0; ++i) std::printf(" IO%zu", i + 1);
    std::printf("\n%-6s %-8s %-12s %-8s\n", "conn", "accept", "established", "message");

    std::set<long> usedIo;
    for (int i = 1; i <= connections; ++i) {
        std::string name = connName(rec, i);
        long acc = only(rec.tidsOf("accept", name), "accept");
        long est = only(rec.tidsOf("established", name), "established");
        long msg = only(rec.tidsOf("message", name), "message(两次收包)");
        std::printf("#%-5d %-8s %-12s %-8s\n", i, label(acc).c_str(), label(est).c_str(),
                    label(msg).c_str());
        check(acc == roles.base, "accept 永远在 base loop 线程");
        check(est == msg, "同一连接的注册回调与收包回调在同一线程");
        if (ioThreads == 0) {
            check(est == roles.base, "0 个 I/O 线程时连接也归 base loop");
        } else {
            check(est != roles.base, "有 I/O 线程时连接不在 base loop");
            long expect = roles.io[static_cast<size_t>(i - 1) % roles.io.size()];
            check(est == expect, "连接按轮询分配给 I/O loop");
        }
        usedIo.insert(est);
    }
    check(rec.count("closed") == static_cast<size_t>(connections), "closed 次数");
    if (ioThreads > 0 && connections >= ioThreads)
        check(usedIo.size() == static_cast<size_t>(ioThreads), "每个 I/O loop 都应分到连接");
    std::printf("OK\n\n");
}

void scenarioBlockedLoop(int ioThreads) {
    Recorder rec;
    LabOptions opt;
    opt.ioThreads = ioThreads;
    opt.slowMs = 300;
    double latB = 0, latC = 0;
    runServerWithDriver(opt, rec, [&](int port) {
        LabClient a(port), b(port), c(port);  // 依次 accept：#1 #2 #3
        check(rec.waitCount("established", 3, std::chrono::seconds(3)), "三条连接都应注册完成");
        a.send("slow");
        check(rec.waitCount("message", 1, std::chrono::seconds(3)), "A 的回调应已开始");
        b.send("fast-B");
        c.send("fast-C");
        latB = b.recvExactly(6, "fast-B");
        latC = c.recvExactly(6, "fast-C");
        a.recvExactly(4, "slow");
    });
    std::printf("== 阻塞场景: I/O 线程数 = %d；#1 回调睡 300ms ==\n", ioThreads);
    std::printf("连接 #2 回显延迟 = %.0f ms, 连接 #3 回显延迟 = %.0f ms\n", latB, latC);
    const bool shares1 = ioThreads == 0 || ioThreads == 1;  // #2 与 #1 同 loop
    const bool shares3 = ioThreads == 0 || ioThreads == 1 || ioThreads == 2;  // #3 与 #1 同 loop
    check(shares1 ? latB > 200 : latB < 150, "#2 延迟与是否和 #1 同 loop 一致");
    check(shares3 ? latC > 200 : latC < 150, "#3 延迟与是否和 #1 同 loop 一致");
    std::printf("OK\n\n");
}
