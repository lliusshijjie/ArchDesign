#include "bidi_runtime.hpp"

const char* statusCodeName(StatusCode code)
{
    switch (code) {
    case StatusCode::kOk:
        return "OK";
    case StatusCode::kCancelled:
        return "CANCELLED";
    case StatusCode::kPermissionDenied:
        return "PERMISSION_DENIED";
    case StatusCode::kInternal:
        return "INTERNAL";
    }
    return "UNKNOWN";
}

void ClientBidiReactor::attachBridge(std::shared_ptr<BidiStreamBridge> bridge)
{
    bridge_ = std::move(bridge);
    bridge_->registerClient(this);
}

void ClientBidiReactor::AddHold()
{
    bridge_->clientAddHold();
}

void ClientBidiReactor::RemoveHold()
{
    bridge_->clientRemoveHold();
}

void ClientBidiReactor::StartCall()
{
    bridge_->clientStartCall();
}

void ClientBidiReactor::StartRead(OwnedMessage* msg)
{
    bridge_->clientStartRead(msg);
}

void ClientBidiReactor::StartWrite(const OwnedMessage* msg)
{
    bridge_->clientStartWrite(const_cast<OwnedMessage*>(msg));
}

void ClientBidiReactor::StartWritesDone()
{
    bridge_->clientStartWritesDone();
}

void ClientBidiReactor::TryCancel()
{
    bridge_->clientTryCancel();
}

void ServerBidiReactor::attachBridge(std::shared_ptr<BidiStreamBridge> bridge)
{
    bridge_ = std::move(bridge);
    bridge_->registerServer(this);
}

void ServerBidiReactor::StartRead(OwnedMessage* msg)
{
    bridge_->serverStartRead(msg);
}

void ServerBidiReactor::StartWrite(const OwnedMessage* msg)
{
    bridge_->serverStartWrite(const_cast<OwnedMessage*>(msg));
}

void ServerBidiReactor::Finish(const Status& s)
{
    bridge_->serverFinish(s);
}

std::shared_ptr<BidiStreamBridge> BidiStreamBridge::create(
    CallbackExecutor& exec,
    OwnershipTracker& tracker,
    std::chrono::milliseconds write_delay)
{
    return std::shared_ptr<BidiStreamBridge>(new BidiStreamBridge(exec, tracker, write_delay));
}

BidiStreamBridge::BidiStreamBridge(CallbackExecutor& exec,
                                   OwnershipTracker& tracker,
                                   std::chrono::milliseconds write_delay)
    : exec_(exec), tracker_(tracker), write_delay_(write_delay) {}

void BidiStreamBridge::registerClient(ClientBidiReactor* client)
{
    std::lock_guard<std::mutex> lk(mu_);
    client_ = client;
}

void BidiStreamBridge::registerServer(ServerBidiReactor* server)
{
    std::lock_guard<std::mutex> lk(mu_);
    server_ = server;
    tryDispatchServerReadLocked();
}

void BidiStreamBridge::clientAddHold()
{
    std::lock_guard<std::mutex> lk(mu_);
    if (client_started_) {
        tracker_.recordViolation("client",
                                 ViolationKind::kAddHoldAfterStartCall,
                                 "AddHold called after StartCall");
        return;
    }
    ++client_holds_;
    tracker_.recordEvent("client", "AddHold", 0, "-", client_active_ops_, client_holds_);
}

void BidiStreamBridge::clientRemoveHold()
{
    std::lock_guard<std::mutex> lk(mu_);
    if (client_holds_ <= 0) {
        tracker_.recordViolation("client",
                                 ViolationKind::kRemoveHoldUnderflow,
                                 "RemoveHold called when holds == 0");
        return;
    }
    --client_holds_;
    tracker_.recordEvent("client", "RemoveHold", 0, "-", client_active_ops_, client_holds_);
    maybeScheduleClientDoneLocked();
}

void BidiStreamBridge::clientStartCall()
{
    std::lock_guard<std::mutex> lk(mu_);
    client_started_ = true;
    tracker_.recordEvent("client", "StartCall", 0, "-", client_active_ops_, client_holds_);
    tryDispatchClientReadLocked();
    maybeScheduleClientDoneLocked();
}

void BidiStreamBridge::clientStartRead(OwnedMessage* msg)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (client_read_state_ != OpState::kIdle) {
        tracker_.recordViolation("client",
                                 ViolationKind::kDoubleStartRead,
                                 "second StartRead before prior OnReadDone");
        return;
    }
    client_read_state_ = OpState::kInFlight;
    client_read_buf_ = msg;
    ++client_active_ops_;
    msg->owner = Owner::kRuntimeReadBorrow;
    msg->tracker = &tracker_;
    msg->side = "client";
    tracker_.onBorrowBegin("client", true);
    tracker_.recordEvent("client", "StartRead", 0, "APP -> RUNTIME_READ", client_active_ops_, client_holds_);
    tryDispatchClientReadLocked();
}

void BidiStreamBridge::clientStartWrite(OwnedMessage* msg)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (client_writes_done_) {
        tracker_.recordViolation("client",
                                 ViolationKind::kWriteAfterHalfCloseOrFinish,
                                 "StartWrite called after StartWritesDone");
        return;
    }
    if (client_write_state_ != OpState::kIdle) {
        tracker_.recordViolation("client",
                                 ViolationKind::kDoubleStartWrite,
                                 "second StartWrite before prior OnWriteDone");
        return;
    }
    if (msg->id == 0) {
        msg->id = next_wire_id_++;
    }
    client_write_state_ = OpState::kInFlight;
    ++client_active_ops_;
    msg->owner = Owner::kRuntimeWriteBorrow;
    msg->tracker = &tracker_;
    msg->side = "client";
    tracker_.onBorrowBegin("client", false);
    tracker_.recordEvent("client",
                         "StartWrite",
                         msg->id,
                         "APP -> RUNTIME_WRITE",
                         client_active_ops_,
                         client_holds_,
                         msg->payload);

    auto self = shared_from_this();
    exec_.postAfter(write_delay_, [self, msg]() {
        ClientBidiReactor* target = nullptr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            if (!self->cancelled_ && !self->server_finished_ && !self->c2s_closed_) {
                self->c2s_queue_.push_back(WirePacket{msg->id, msg->payload});
                self->tryDispatchServerReadLocked();
                ok = true;
            }
            msg->owner = Owner::kApplication;
            self->tracker_.onBorrowEnd("client", false);
            self->tracker_.recordEvent("client",
                                       "OnWriteDone",
                                       msg->id,
                                       "RUNTIME_WRITE -> APP",
                                       self->client_active_ops_,
                                       self->client_holds_,
                                       ok ? "ok=1" : "ok=0");
            self->client_write_state_ = OpState::kIdle;
            target = self->client_;
        }
        if (target != nullptr) {
            target->OnWriteDone(ok);
        }
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            --self->client_active_ops_;
            self->maybeScheduleClientDoneLocked();
        }
    });
}

void BidiStreamBridge::clientStartWritesDone()
{
    std::lock_guard<std::mutex> lk(mu_);
    if (client_writes_done_) {
        return;
    }
    client_writes_done_ = true;
    ++client_active_ops_;
    tracker_.recordEvent("client", "StartWritesDone", 0, "-", client_active_ops_, client_holds_);

    auto self = shared_from_this();
    exec_.post([self]() {
        ClientBidiReactor* target = nullptr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            self->c2s_closed_ = true;
            self->tryDispatchServerReadLocked();
            ok = !self->cancelled_;
            self->tracker_.recordEvent("client",
                                       "OnWritesDoneDone",
                                       0,
                                       "-",
                                       self->client_active_ops_,
                                       self->client_holds_,
                                       ok ? "ok=1" : "ok=0");
            target = self->client_;
        }
        if (target != nullptr) {
            target->OnWritesDoneDone(ok);
        }
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            --self->client_active_ops_;
            self->maybeScheduleClientDoneLocked();
        }
    });
}

void BidiStreamBridge::clientTryCancel()
{
    std::lock_guard<std::mutex> lk(mu_);
    if (cancelled_ || server_finished_) {
        return;
    }
    cancelled_ = true;
    c2s_closed_ = true;
    s2c_closed_ = true;
    final_status_ = Status{StatusCode::kCancelled, "client cancelled"};
    tracker_.recordEvent("client", "TryCancel", 0, "-", client_active_ops_, client_holds_);

    tryDispatchClientReadLocked();
    tryDispatchServerReadLocked();

    if (server_ != nullptr && !server_cancel_scheduled_) {
        server_cancel_scheduled_ = true;
        ++server_active_ops_;
        auto self = shared_from_this();
        exec_.post([self]() {
            ServerBidiReactor* target = nullptr;
            {
                std::lock_guard<std::mutex> lk2(self->mu_);
                self->tracker_.recordEvent("server",
                                           "OnCancel",
                                           0,
                                           "-",
                                           self->server_active_ops_,
                                           0);
                target = self->server_;
            }
            if (target != nullptr) {
                target->OnCancel();
            }
            {
                std::lock_guard<std::mutex> lk2(self->mu_);
                --self->server_active_ops_;
                self->maybeScheduleServerDoneLocked();
            }
        });
    }
}

void BidiStreamBridge::serverStartRead(OwnedMessage* msg)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (server_read_state_ != OpState::kIdle) {
        tracker_.recordViolation("server",
                                 ViolationKind::kDoubleStartRead,
                                 "second StartRead before prior OnReadDone");
        return;
    }
    server_read_state_ = OpState::kInFlight;
    server_read_buf_ = msg;
    ++server_active_ops_;
    msg->owner = Owner::kRuntimeReadBorrow;
    msg->tracker = &tracker_;
    msg->side = "server";
    tracker_.onBorrowBegin("server", true);
    tracker_.recordEvent("server", "StartRead", 0, "APP -> RUNTIME_READ", server_active_ops_, 0);
    tryDispatchServerReadLocked();
}

void BidiStreamBridge::serverStartWrite(OwnedMessage* msg)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (server_finished_) {
        tracker_.recordViolation("server",
                                 ViolationKind::kWriteAfterHalfCloseOrFinish,
                                 "StartWrite called after Finish");
        return;
    }
    if (server_write_state_ != OpState::kIdle) {
        tracker_.recordViolation("server",
                                 ViolationKind::kDoubleStartWrite,
                                 "second StartWrite before prior OnWriteDone");
        return;
    }
    if (msg->id == 0) {
        msg->id = next_wire_id_++;
    }
    server_write_state_ = OpState::kInFlight;
    ++server_active_ops_;
    msg->owner = Owner::kRuntimeWriteBorrow;
    msg->tracker = &tracker_;
    msg->side = "server";
    tracker_.onBorrowBegin("server", false);
    tracker_.recordEvent("server",
                         "StartWrite",
                         msg->id,
                         "APP -> RUNTIME_WRITE",
                         server_active_ops_,
                         0,
                         msg->payload);

    auto self = shared_from_this();
    exec_.postAfter(write_delay_, [self, msg]() {
        ServerBidiReactor* target = nullptr;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            if (!self->cancelled_ && !self->server_finished_ && !self->s2c_closed_) {
                self->s2c_queue_.push_back(WirePacket{msg->id, msg->payload});
                self->tryDispatchClientReadLocked();
                ok = true;
            }
            msg->owner = Owner::kApplication;
            self->tracker_.onBorrowEnd("server", false);
            self->tracker_.recordEvent("server",
                                       "OnWriteDone",
                                       msg->id,
                                       "RUNTIME_WRITE -> APP",
                                       self->server_active_ops_,
                                       0,
                                       ok ? "ok=1" : "ok=0");
            self->server_write_state_ = OpState::kIdle;
            target = self->server_;
        }
        if (target != nullptr) {
            target->OnWriteDone(ok);
        }
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            --self->server_active_ops_;
            self->maybeScheduleServerDoneLocked();
        }
    });
}

void BidiStreamBridge::serverFinish(const Status& s)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (server_finished_) {
        tracker_.recordViolation("server",
                                 ViolationKind::kFinishAfterFinish,
                                 "Finish called more than once");
        return;
    }
    server_finished_ = true;
    s2c_closed_ = true;
    final_status_ = cancelled_ ? Status{StatusCode::kCancelled, "client cancelled"} : s;
    tracker_.recordEvent("server",
                         "Finish",
                         0,
                         "-",
                         server_active_ops_,
                         0,
                         statusCodeName(final_status_.code));
    tryDispatchClientReadLocked();
    maybeScheduleServerDoneLocked();
    maybeScheduleClientDoneLocked();
}

void BidiStreamBridge::tryDispatchClientReadLocked()
{
    if (!client_started_ || client_read_state_ != OpState::kInFlight) {
        return;
    }
    bool ok = false;
    WirePacket pkt;
    if (!cancelled_ && !s2c_queue_.empty()) {
        pkt = std::move(s2c_queue_.front());
        s2c_queue_.pop_front();
        ok = true;
    } else if (cancelled_ || s2c_closed_) {
        ok = false;
    } else {
        return;
    }

    client_read_state_ = OpState::kScheduled;
    OwnedMessage* buf = client_read_buf_;
    client_read_buf_ = nullptr;
    auto self = shared_from_this();

    exec_.post([self, buf, ok, pkt = std::move(pkt)]() mutable {
        ClientBidiReactor* target = nullptr;
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            if (ok) {
                buf->id = pkt.msg_id;
                buf->payload = std::move(pkt.payload);
            }
            buf->owner = Owner::kApplication;
            self->tracker_.onBorrowEnd("client", true);
            self->tracker_.recordEvent("client",
                                       "OnReadDone",
                                       ok ? buf->id : 0,
                                       "RUNTIME_READ -> APP",
                                       self->client_active_ops_,
                                       self->client_holds_,
                                       ok ? ("ok=1:" + buf->payload) : "ok=0(EOF)");
            self->client_read_state_ = OpState::kIdle;
            target = self->client_;
        }
        if (target != nullptr) {
            target->OnReadDone(ok);
        }
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            --self->client_active_ops_;
            self->maybeScheduleClientDoneLocked();
        }
    });
}

void BidiStreamBridge::tryDispatchServerReadLocked()
{
    if (server_ == nullptr || server_read_state_ != OpState::kInFlight) {
        return;
    }
    bool ok = false;
    WirePacket pkt;
    if (!cancelled_ && !c2s_queue_.empty()) {
        pkt = std::move(c2s_queue_.front());
        c2s_queue_.pop_front();
        ok = true;
    } else if (cancelled_ || c2s_closed_) {
        ok = false;
    } else {
        return;
    }

    server_read_state_ = OpState::kScheduled;
    OwnedMessage* buf = server_read_buf_;
    server_read_buf_ = nullptr;
    auto self = shared_from_this();

    exec_.post([self, buf, ok, pkt = std::move(pkt)]() mutable {
        ServerBidiReactor* target = nullptr;
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            if (ok) {
                buf->id = pkt.msg_id;
                buf->payload = std::move(pkt.payload);
            }
            buf->owner = Owner::kApplication;
            self->tracker_.onBorrowEnd("server", true);
            self->tracker_.recordEvent("server",
                                       "OnReadDone",
                                       ok ? buf->id : 0,
                                       "RUNTIME_READ -> APP",
                                       self->server_active_ops_,
                                       0,
                                       ok ? ("ok=1:" + buf->payload) : "ok=0(EOF)");
            self->server_read_state_ = OpState::kIdle;
            target = self->server_;
        }
        if (target != nullptr) {
            target->OnReadDone(ok);
        }
        {
            std::lock_guard<std::mutex> lk2(self->mu_);
            --self->server_active_ops_;
            self->maybeScheduleServerDoneLocked();
        }
    });
}

void BidiStreamBridge::maybeScheduleClientDoneLocked()
{
    if (client_ == nullptr || !client_started_ || !server_finished_ ||
        client_active_ops_ != 0 || client_holds_ != 0 || client_done_scheduled_) {
        return;
    }
    client_done_scheduled_ = true;
    ClientBidiReactor* target = client_;
    client_ = nullptr;
    Status status = final_status_;
    auto self = shared_from_this();

    exec_.post([self, target, status]() {
        self->tracker_.recordEvent("client",
                                   "OnDone",
                                   0,
                                   "-",
                                   0,
                                   0,
                                   statusCodeName(status.code));
        self->tracker_.markDone("client");
        target->OnDone(status);
    });
}

void BidiStreamBridge::maybeScheduleServerDoneLocked()
{
    if (server_ == nullptr || !server_finished_ ||
        server_active_ops_ != 0 || server_done_scheduled_) {
        return;
    }
    server_done_scheduled_ = true;
    ServerBidiReactor* target = server_;
    server_ = nullptr;
    auto self = shared_from_this();

    exec_.post([self, target]() {
        self->tracker_.recordEvent("server", "OnDone", 0, "-", 0, 0, "self-cleanup");
        self->tracker_.markDone("server");
        target->OnDone();
    });
}

bool BidiStreamBridge::isServerFinished() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return server_finished_;
}

int BidiStreamBridge::currentClientHolds() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return client_holds_;
}
