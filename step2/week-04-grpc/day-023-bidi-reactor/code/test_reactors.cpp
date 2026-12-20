#include "test_reactors.hpp"

void ClientDoneSync::notify(const Status& s)
{
    {
        std::lock_guard<std::mutex> lk(mu_);
        status_ = s;
        done_ = true;
    }
    cv_.notify_all();
}

bool ClientDoneSync::wait(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lk(mu_);
    return cv_.wait_for(lk, timeout, [&]() { return done_; });
}

bool ClientDoneSync::isDone() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return done_;
}

Status ClientDoneSync::status() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return status_;
}

FanoutEchoServerReactor::FanoutEchoServerReactor(std::shared_ptr<BidiStreamBridge> bridge,
                                                 OwnershipTracker& tracker,
                                                 std::atomic<bool>& destroyed)
    : tracker_(tracker), destroyed_(destroyed)
{
    attachBridge(std::move(bridge));
    StartRead(&in_msg_);
}

FanoutEchoServerReactor::~FanoutEchoServerReactor()
{
    tracker_.recordEvent("server", "ReactorDestroyed", 0, "-", 0, 0, "~FanoutEchoServerReactor");
    destroyed_.store(true);
}

void FanoutEchoServerReactor::OnReadDone(bool ok)
{
    std::lock_guard<std::mutex> lk(mu_);
    if (cancelled_ || finish_called_) {
        return;  // 已派发的读回调可能晚于 OnCancel 到达，不再启动读写。
    }
    if (ok) {
        const std::string base = in_msg_.payload;
        write_queue_.push_back(OwnedMessage{0, base + "#1"});
        write_queue_.push_back(OwnedMessage{0, base + "#2"});
        maybeStartNextWriteLocked();
        StartRead(&in_msg_);
    } else {
        read_closed_ = true;
        maybeFinishLocked();
    }
}

void FanoutEchoServerReactor::OnWriteDone(bool ok)
{
    std::lock_guard<std::mutex> lk(mu_);
    write_in_flight_ = false;
    if (!write_queue_.empty()) {
        write_queue_.pop_front();
    }
    if (ok) {
        maybeStartNextWriteLocked();
    }
    maybeFinishLocked();
}

void FanoutEchoServerReactor::OnCancel()
{
    std::lock_guard<std::mutex> lk(mu_);
    cancelled_ = true;
    maybeFinishLocked();
}

void FanoutEchoServerReactor::OnDone()
{
    delete this;
}

void FanoutEchoServerReactor::maybeStartNextWriteLocked()
{
    if (!write_in_flight_ && !write_queue_.empty() && !finish_called_ && !cancelled_) {
        write_in_flight_ = true;
        StartWrite(&write_queue_.front());
    }
}

void FanoutEchoServerReactor::maybeFinishLocked()
{
    // Finish 占用写方向。即使已经取消，也要等 OnWriteDone 归还队首消息。
    if (finish_called_ || write_in_flight_) {
        return;
    }
    if (cancelled_ || (read_closed_ && write_queue_.empty())) {
        finish_called_ = true;
        Finish(cancelled_ ? Status{StatusCode::kCancelled, "cancelled"} : Status{StatusCode::kOk, ""});
    }
}

QueuedBidiClientReactor::QueuedBidiClientReactor(std::shared_ptr<BidiStreamBridge> bridge,
                                                 std::vector<std::string> requests)
{
    attachBridge(std::move(bridge));
    for (size_t i = 0; i < requests.size(); ++i) {
        write_queue_.push_back(OwnedMessage{static_cast<uint64_t>(i + 1), std::move(requests[i])});
    }
}

void QueuedBidiClientReactor::begin()
{
    StartCall();
    StartRead(&in_msg_);
    std::lock_guard<std::mutex> lk(mu_);
    maybeStartNextWriteLocked();
}

void QueuedBidiClientReactor::OnReadDone(bool ok)
{
    if (ok) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            replies_.push_back(in_msg_.payload);
        }
        StartRead(&in_msg_);
    }
}

void QueuedBidiClientReactor::OnWriteDone(bool ok)
{
    std::lock_guard<std::mutex> lk(mu_);
    write_in_flight_ = false;
    if (!write_queue_.empty()) {
        write_queue_.pop_front();
    }
    if (ok) {
        maybeStartNextWriteLocked();
    }
}

void QueuedBidiClientReactor::OnDone(const Status& s)
{
    sync_.notify(s);
}

std::vector<std::string> QueuedBidiClientReactor::replies() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return replies_;
}

void QueuedBidiClientReactor::maybeStartNextWriteLocked()
{
    if (write_in_flight_ || writes_done_sent_) {
        return;
    }
    if (!write_queue_.empty()) {
        write_in_flight_ = true;
        StartWrite(&write_queue_.front());
    } else {
        writes_done_sent_ = true;
        StartWritesDone();
    }
}

HoldClientReactor::HoldClientReactor(std::shared_ptr<BidiStreamBridge> bridge)
{
    attachBridge(std::move(bridge));
}

ImmediateDenyServerReactor::ImmediateDenyServerReactor(std::shared_ptr<BidiStreamBridge> bridge)
{
    attachBridge(std::move(bridge));
    StartRead(&in_msg_);
}

void ImmediateDenyServerReactor::OnReadDone(bool /*ok*/)
{
    if (!finished_) {
        finished_ = true;
        Finish(Status{StatusCode::kPermissionDenied, "quota exceeded"});
    }
}

FaultyWriteClientReactor::FaultyWriteClientReactor(std::shared_ptr<BidiStreamBridge> bridge)
{
    attachBridge(std::move(bridge));
}

void FaultyWriteClientReactor::triggerViolations()
{
    StartCall();
    StartRead(&in_msg_);
    m1_.payload = "first";
    m2_.payload = "double-write";
    m3_.payload = "after-half-close";
    StartWrite(&m1_);
    StartWrite(&m2_);  // 违规 1：m1 尚未 OnWriteDone 就第二次 StartWrite
}

void FaultyWriteClientReactor::OnReadDone(bool ok)
{
    if (ok) {
        StartRead(&in_msg_);
    }
}

void FaultyWriteClientReactor::OnWriteDone(bool /*ok*/)
{
    StartWritesDone();
    StartWrite(&m3_);  // 违规 2：StartWritesDone 之后继续 StartWrite
}

CancelAndMutateClientReactor::CancelAndMutateClientReactor(std::shared_ptr<BidiStreamBridge> bridge)
{
    attachBridge(std::move(bridge));
}

void CancelAndMutateClientReactor::runAndCancel()
{
    StartCall();
    StartRead(&in_msg_);
    out_msg_.id = 99;
    out_msg_.payload = "cancel-me";
    StartWrite(&out_msg_);
    // 违规 3：在 RUNTIME_WRITE 借用期间试图改写缓冲（应被 OwnedMessage::mutate 拦截）
    out_msg_.mutate("illegal-mutation");
}

void CancelAndMutateClientReactor::OnReadDone(bool ok)
{
    if (ok) {
        StartRead(&in_msg_);
    }
}
