#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

// 记录“哪个事件在哪个线程发生”。所有线程都可以追加，测试线程读取快照。
struct Event {
    std::string kind;  // base-loop / loop-start / accept / established / message / closed
    std::string conn;  // 连接名；loop-start 为空
    long tid;          // muduo CurrentThread::tid()
};

class Recorder {
public:
    void add(std::string kind, std::string conn, long tid);
    std::vector<Event> snapshot() const;
    // 等到某类事件至少出现 n 次；超时返回 false。
    bool waitCount(const std::string& kind, size_t n, std::chrono::milliseconds timeout);
    size_t count(const std::string& kind) const;
    // 某连接上某类事件的线程集合（按出现顺序去重）。
    std::vector<long> tidsOf(const std::string& kind, const std::string& conn) const;

private:
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<Event> events_;
};
