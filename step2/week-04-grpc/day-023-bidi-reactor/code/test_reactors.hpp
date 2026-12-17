#pragma once

#include "bidi_runtime.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// 供测试客户端 Reactor 复用的终态等待原语。
class ClientDoneSync {
public:
    void notify(const Status& s);
    bool wait(std::chrono::milliseconds timeout);
    bool isDone() const;
    Status status() const;

private:
    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool done_ = false;
    Status status_;
};

// 1-to-2 双向流服务端 Reactor：在构造函数中发起首次 StartRead，借助写队列保证同时最多 1 个在途 StartWrite，并在 OnDone 中 delete this。
class FanoutEchoServerReactor final : public ServerBidiReactor {
public:
    FanoutEchoServerReactor(std::shared_ptr<BidiStreamBridge> bridge,
                            OwnershipTracker& tracker,
                            std::atomic<bool>& destroyed);
    ~FanoutEchoServerReactor() override;

    void OnReadDone(bool ok) override;
    void OnWriteDone(bool ok) override;
    void OnCancel() override;
    void OnDone() override;

private:
    void maybeStartNextWriteLocked();
    void maybeFinishLocked();

    std::mutex mu_;
    OwnershipTracker& tracker_;
    std::atomic<bool>& destroyed_;
    OwnedMessage in_msg_;
    std::deque<OwnedMessage> write_queue_;
    bool write_in_flight_ = false;
    bool read_closed_ = false;
    bool cancelled_ = false;
    bool finish_called_ = false;
};

// 全双工客户端 Reactor：利用写队列并发发送请求，同时并发 StartRead 收集全部回显。
class QueuedBidiClientReactor final : public ClientBidiReactor {
public:
    QueuedBidiClientReactor(std::shared_ptr<BidiStreamBridge> bridge,
                            std::vector<std::string> requests);

    void begin();
    void OnReadDone(bool ok) override;
    void OnWriteDone(bool ok) override;
    void OnDone(const Status& s) override;

    bool waitForDone(std::chrono::milliseconds timeout) { return sync_.wait(timeout); }
    Status finalStatus() const { return sync_.status(); }
    std::vector<std::string> replies() const;

private:
    void maybeStartNextWriteLocked();

    mutable std::mutex mu_;
    ClientDoneSync sync_;
    OwnedMessage in_msg_;
    std::deque<OwnedMessage> write_queue_;
    bool write_in_flight_ = false;
    bool writes_done_sent_ = false;
    std::vector<std::string> replies_;
};

// 演示 AddHold/RemoveHold 保护外部异步线程持有 Reactor 指针。
class HoldClientReactor final : public ClientBidiReactor {
public:
    explicit HoldClientReactor(std::shared_ptr<BidiStreamBridge> bridge);

    void OnReadDone(bool /*ok*/) override {}
    void OnWriteDone(bool /*ok*/) override {}
    void OnDone(const Status& s) override { sync_.notify(s); }

    bool waitForDone(std::chrono::milliseconds timeout) { return sync_.wait(timeout); }
    bool isDone() const { return sync_.isDone(); }
    Status finalStatus() const { return sync_.status(); }

private:
    ClientDoneSync sync_;
};

class ImmediateDenyServerReactor final : public ServerBidiReactor {
public:
    explicit ImmediateDenyServerReactor(std::shared_ptr<BidiStreamBridge> bridge);

    void OnReadDone(bool ok) override;
    void OnWriteDone(bool /*ok*/) override {}
    void OnDone() override { delete this; }

private:
    OwnedMessage in_msg_;
    bool finished_ = false;
};

// 刻意触发双写、半关闭后写，验证运行时的状态机防线。
class FaultyWriteClientReactor final : public ClientBidiReactor {
public:
    explicit FaultyWriteClientReactor(std::shared_ptr<BidiStreamBridge> bridge);

    void triggerViolations();
    void OnReadDone(bool ok) override;
    void OnWriteDone(bool ok) override;
    void OnDone(const Status& s) override { sync_.notify(s); }

    bool waitForDone(std::chrono::milliseconds timeout) { return sync_.wait(timeout); }

private:
    ClientDoneSync sync_;
    OwnedMessage in_msg_;
    OwnedMessage m1_;
    OwnedMessage m2_;
    OwnedMessage m3_;
};

// 在写借用期间原地尝试改写缓冲区，并在服务端未完成时中途取消。
class CancelAndMutateClientReactor final : public ClientBidiReactor {
public:
    explicit CancelAndMutateClientReactor(std::shared_ptr<BidiStreamBridge> bridge);

    void runAndCancel();
    void OnReadDone(bool ok) override;
    void OnWriteDone(bool /*ok*/) override {}
    void OnDone(const Status& s) override { sync_.notify(s); }

    bool waitForDone(std::chrono::milliseconds timeout) { return sync_.wait(timeout); }
    Status finalStatus() const { return sync_.status(); }

private:
    ClientDoneSync sync_;
    OwnedMessage in_msg_;
    OwnedMessage out_msg_;
};
