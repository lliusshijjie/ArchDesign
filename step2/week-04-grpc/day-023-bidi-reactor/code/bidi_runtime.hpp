#pragma once

#include "callback_executor.hpp"
#include "ownership_tracker.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

enum class StatusCode {
    kOk,
    kCancelled,
    kPermissionDenied,
    kInternal
};

const char* statusCodeName(StatusCode code);

struct Status {
    StatusCode code = StatusCode::kOk;
    std::string message;
};

class BidiStreamBridge;

// 对齐 gRPC C++ ClientBidiReactor 接口：支持 AddHold/RemoveHold、全双工读写、半关闭与终态回调。
class ClientBidiReactor {
public:
    virtual ~ClientBidiReactor() = default;

    void attachBridge(std::shared_ptr<BidiStreamBridge> bridge);

    void AddHold();
    void RemoveHold();
    void StartCall();
    void StartRead(OwnedMessage* msg);
    void StartWrite(const OwnedMessage* msg);
    void StartWritesDone();
    void TryCancel();

    virtual void OnReadDone(bool ok) = 0;
    virtual void OnWriteDone(bool ok) = 0;
    virtual void OnWritesDoneDone(bool /*ok*/) {}
    virtual void OnDone(const Status& s) = 0;

private:
    std::shared_ptr<BidiStreamBridge> bridge_;
};

// 对齐 gRPC C++ ServerBidiReactor 接口：常在构造函数内 StartRead，在 OnDone() 里自毁 (delete this)。
class ServerBidiReactor {
public:
    virtual ~ServerBidiReactor() = default;

    void attachBridge(std::shared_ptr<BidiStreamBridge> bridge);

    void StartRead(OwnedMessage* msg);
    void StartWrite(const OwnedMessage* msg);
    void Finish(const Status& s);

    virtual void OnReadDone(bool ok) = 0;
    virtual void OnWriteDone(bool ok) = 0;
    virtual void OnCancel() {}
    virtual void OnDone() = 0;

private:
    std::shared_ptr<BidiStreamBridge> bridge_;
};

// 全双工调用桥：管理客户端/服务端双向队列、操作引用计数、AddHold 门禁与 OnDone 屏障。
class BidiStreamBridge : public std::enable_shared_from_this<BidiStreamBridge> {
public:
    static std::shared_ptr<BidiStreamBridge> create(
        CallbackExecutor& exec,
        OwnershipTracker& tracker,
        std::chrono::milliseconds write_delay = std::chrono::milliseconds{4});

    void registerClient(ClientBidiReactor* client);
    void registerServer(ServerBidiReactor* server);

    void clientAddHold();
    void clientRemoveHold();
    void clientStartCall();
    void clientStartRead(OwnedMessage* msg);
    void clientStartWrite(OwnedMessage* msg);
    void clientStartWritesDone();
    void clientTryCancel();

    void serverStartRead(OwnedMessage* msg);
    void serverStartWrite(OwnedMessage* msg);
    void serverFinish(const Status& s);

    bool isServerFinished() const;
    int currentClientHolds() const;

private:
    enum class OpState {
        kIdle,
        kInFlight,
        kScheduled
    };

    struct WirePacket {
        uint64_t msg_id = 0;
        std::string payload;
    };

    BidiStreamBridge(CallbackExecutor& exec,
                     OwnershipTracker& tracker,
                     std::chrono::milliseconds write_delay);

    void tryDispatchClientReadLocked();
    void tryDispatchServerReadLocked();
    void maybeScheduleClientDoneLocked();
    void maybeScheduleServerDoneLocked();

    CallbackExecutor& exec_;
    OwnershipTracker& tracker_;
    std::chrono::milliseconds write_delay_;

    mutable std::mutex mu_;
    ClientBidiReactor* client_ = nullptr;
    ServerBidiReactor* server_ = nullptr;

    bool client_started_ = false;
    int client_holds_ = 0;
    int client_active_ops_ = 0;
    int server_active_ops_ = 0;

    OpState client_read_state_ = OpState::kIdle;
    OpState client_write_state_ = OpState::kIdle;
    OpState server_read_state_ = OpState::kIdle;
    OpState server_write_state_ = OpState::kIdle;

    OwnedMessage* client_read_buf_ = nullptr;
    OwnedMessage* server_read_buf_ = nullptr;

    std::deque<WirePacket> c2s_queue_;
    std::deque<WirePacket> s2c_queue_;
    uint64_t next_wire_id_ = 1;

    bool client_writes_done_ = false;
    bool c2s_closed_ = false;
    bool s2c_closed_ = false;
    bool server_finished_ = false;
    bool cancelled_ = false;
    bool server_cancel_scheduled_ = false;
    bool client_done_scheduled_ = false;
    bool server_done_scheduled_ = false;
    Status final_status_;
};
