#include "budgeted_rpc_engine.hpp"

#include <algorithm>
#include <stdexcept>

const char* labStatusName(LabStatusCode code)
{
    switch (code) {
    case LabStatusCode::kOk:
        return "OK";
    case LabStatusCode::kCancelled:
        return "CANCELLED";
    case LabStatusCode::kDeadlineExceeded:
        return "DEADLINE_EXCEEDED";
    case LabStatusCode::kResourceExhausted:
        return "RESOURCE_EXHAUSTED";
    case LabStatusCode::kInternal:
        return "INTERNAL";
    case LabStatusCode::kUnavailable:
        return "UNAVAILABLE";
    }
    return "UNKNOWN";
}

BudgetedHttp2Endpoint::BudgetedHttp2Endpoint(EndpointConfig cfg)
    : cfg_(cfg), conn_s2c_window_(cfg.initial_conn_window) {}

void BudgetedHttp2Endpoint::openStream(uint32_t stream_id,
                                       std::chrono::milliseconds deadline_budget,
                                       std::function<void(LabStatusCode)> on_done,
                                       std::function<void()> cleanup_hook)
{
    Stream s;
    s.id = stream_id;
    s.deadline = Clock::now() + deadline_budget;
    s.s2c_window = cfg_.initial_stream_window;
    s.on_done = std::move(on_done);
    s.cleanup_hook = std::move(cleanup_hook);
    streams_.insert_or_assign(stream_id, std::move(s));
}

SendResult BudgetedHttp2Endpoint::clientSendMessage(uint32_t stream_id, const std::string& msg)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.state != LabStreamState::kOpen || it->second.server_finished) {
        return SendResult::kStreamClosed;
    }
    Stream& s = it->second;
    const std::string lpm = encodeLabLpm(msg);
    size_t off = 0;
    while (off < lpm.size()) {
        const size_t n = std::min(cfg_.max_frame_size, lpm.size() - off);
        const std::string wire = encodeLabHttp2Frame(
            LabHttp2Frame{LabFrameType::kData, lab_flags::kNone, stream_id, lpm.substr(off, n)});
        LabHttp2Frame decoded;
        if (!decodeLabHttp2Frame(wire, decoded) || !s.server_deframer.feed(decoded.payload)) {
            return SendResult::kStreamClosed;
        }
        off += n;
    }
    return SendResult::kOk;
}

bool BudgetedHttp2Endpoint::clientHalfClose(uint32_t stream_id)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.state != LabStreamState::kOpen) {
        return false;
    }
    Stream& s = it->second;
    s.client_half_closed = true;
    s.state = LabStreamState::kHalfClosedLocal;
    return s.server_deframer.onEndStream();
}

bool BudgetedHttp2Endpoint::serverRecvMessage(uint32_t stream_id, std::string& out_msg)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.terminated_by_reset) {
        return false;
    }
    return it->second.server_deframer.popMessage(out_msg);
}

bool BudgetedHttp2Endpoint::serverSawClientEof(uint32_t stream_id) const
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        return false;
    }
    const Stream& s = it->second;
    return s.client_half_closed && s.server_deframer.queuedMessages() == 0;
}

bool BudgetedHttp2Endpoint::serverSendInitialHeaders(uint32_t stream_id)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.server_finished || it->second.terminated_by_reset) {
        return false;
    }
    it->second.initial_headers_sent = true;
    return true;
}

SendResult BudgetedHttp2Endpoint::serverSendMessage(uint32_t stream_id, const std::string& msg)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.server_finished || it->second.terminated_by_reset) {
        return SendResult::kStreamClosed;
    }
    Stream& s = it->second;
    if (!s.initial_headers_sent) {
        s.initial_headers_sent = true;
    }
    const std::string lpm = encodeLabLpm(msg);
    if (s.s2c_send_buf.size() + lpm.size() > cfg_.max_send_buffer_bytes) {
        return SendResult::kBackpressureFull;
    }
    s.s2c_send_buf.append(lpm);
    s.peak_s2c_send_buf = std::max(s.peak_s2c_send_buf, s.s2c_send_buf.size());
    return SendResult::kOk;
}

bool BudgetedHttp2Endpoint::serverFinish(uint32_t stream_id, LabStatusCode status)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.server_finished || it->second.terminated_by_reset) {
        return false;
    }
    Stream& s = it->second;
    s.server_finished = true;
    s.final_status = status;
    tryCompleteClientAfterDrain(s);
    return true;
}

size_t BudgetedHttp2Endpoint::pumpServerToClient()
{
    size_t total_sent = 0;
    bool progress = true;
    while (progress) {
        progress = false;
        for (auto& [sid, s] : streams_) {
            if (s.terminated_by_reset || s.s2c_send_buf.empty()) {
                continue;
            }
            if (s.s2c_window <= 0 || conn_s2c_window_ <= 0) {
                ++s.stalled_on_window;
                continue;
            }
            const int64_t quota = std::min<int64_t>({
                static_cast<int64_t>(s.s2c_send_buf.size()),
                static_cast<int64_t>(cfg_.max_frame_size),
                s.s2c_window,
                conn_s2c_window_
            });
            if (quota <= 0) {
                continue;
            }
            const size_t chunk = static_cast<size_t>(quota);
            const std::string wire = encodeLabHttp2Frame(
                LabHttp2Frame{LabFrameType::kData, lab_flags::kNone, sid, s.s2c_send_buf.substr(0, chunk)});
            LabHttp2Frame decoded;
            if (!decodeLabHttp2Frame(wire, decoded)) {
                continue;
            }
            s.s2c_wire_recv_buf.append(decoded.payload);
            s.s2c_send_buf.erase(0, chunk);
            s.s2c_window -= quota;
            conn_s2c_window_ -= quota;
            ++s.data_frames_sent;
            total_sent += chunk;
            progress = true;
        }
    }
    for (auto& [sid, s] : streams_) {
        (void)sid;
        tryCompleteClientAfterDrain(s);
    }
    return total_sent;
}

size_t BudgetedHttp2Endpoint::clientConsumeWire(uint32_t stream_id, size_t max_wire_bytes)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.terminated_by_reset) {
        return 0;
    }
    Stream& s = it->second;
    const size_t take = std::min(max_wire_bytes, s.s2c_wire_recv_buf.size());
    if (take > 0) {
        const std::string_view slice(s.s2c_wire_recv_buf.data(), take);
        s.client_deframer.feed(slice);
        s.s2c_wire_recv_buf.erase(0, take);

        s.s2c_recv_unannounced += static_cast<int64_t>(take);
        conn_s2c_unannounced_ += static_cast<int64_t>(take);
        if (s.s2c_recv_unannounced >= cfg_.window_announce_threshold) {
            s.s2c_window += s.s2c_recv_unannounced;
            s.s2c_recv_unannounced = 0;
            ++s.window_updates_sent;
        }
        if (conn_s2c_unannounced_ >= cfg_.window_announce_threshold) {
            flushConnectionWindowUpdate();
        }
    }
    tryCompleteClientAfterDrain(s);
    return take;
}

bool BudgetedHttp2Endpoint::clientPopMessage(uint32_t stream_id, std::string& out_msg)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        return false;
    }
    Stream& s = it->second;
    const bool got = s.client_deframer.popMessage(out_msg);
    tryCompleteClientAfterDrain(s);
    return got;
}

size_t BudgetedHttp2Endpoint::checkDeadlines()
{
    const auto now = Clock::now();
    size_t expired = 0;
    for (auto& [sid, s] : streams_) {
        if (s.state != LabStreamState::kClosed && !s.terminated_by_reset && now >= s.deadline) {
            cancelStream(sid, LabStatusCode::kDeadlineExceeded);
            ++expired;
        }
    }
    return expired;
}

bool BudgetedHttp2Endpoint::cancelStream(uint32_t stream_id, LabStatusCode reason)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || it->second.state == LabStreamState::kClosed) {
        return false;
    }
    Stream& s = it->second;
    s.terminated_by_reset = true;
    s.server_finished = true;
    s.state = LabStreamState::kClosed;
    s.final_status = reason;
    // 未读字节已经扣过连接窗口，丢弃时和连接上已读未通告的字节一起归还。
    // 流与连接独立累计，流级计数可能已在其他流触发的连接更新中归还。
    conn_s2c_unannounced_ += static_cast<int64_t>(s.s2c_wire_recv_buf.size());
    flushConnectionWindowUpdate();
    s.s2c_recv_unannounced = 0;
    s.s2c_send_buf.clear();
    s.s2c_wire_recv_buf.clear();
    ++rst_frames_sent_;
    runCleanupOnce(s);
    fireOnDoneOnce(s);
    return true;
}

void BudgetedHttp2Endpoint::flushConnectionWindowUpdate()
{
    conn_s2c_window_ += conn_s2c_unannounced_;
    conn_s2c_unannounced_ = 0;
}

void BudgetedHttp2Endpoint::runCleanupOnce(Stream& s)
{
    if (!s.cleanup_ran) {
        s.cleanup_ran = true;
        if (s.cleanup_hook) {
            s.cleanup_hook();
        }
    }
}

void BudgetedHttp2Endpoint::fireOnDoneOnce(Stream& s)
{
    if (s.on_done_count == 0) {
        s.on_done_count = 1;
        if (s.on_done) {
            s.on_done(s.final_status);
        }
    }
}

void BudgetedHttp2Endpoint::tryCompleteClientAfterDrain(Stream& s)
{
    if (s.terminated_by_reset || !s.server_finished || s.state == LabStreamState::kClosed) {
        return;
    }
    if (s.s2c_send_buf.empty() && s.s2c_wire_recv_buf.empty() &&
        s.client_deframer.queuedMessages() == 0) {
        if (!s.client_deframer.onEndStream()) {
            s.final_status = LabStatusCode::kInternal;
        }
        s.state = LabStreamState::kClosed;
        runCleanupOnce(s);
        fireOnDoneOnce(s);
    }
}

StreamSnapshot BudgetedHttp2Endpoint::snapshot(uint32_t stream_id) const
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        throw std::runtime_error("stream not found");
    }
    const Stream& s = it->second;
    return StreamSnapshot{
        s.id,
        s.state,
        s.initial_headers_sent,
        s.client_half_closed,
        s.server_finished,
        s.s2c_send_buf.size(),
        s.peak_s2c_send_buf,
        s.s2c_window,
        s.data_frames_sent,
        s.window_updates_sent,
        s.stalled_on_window,
        s.client_deframer.totalDecoded(),
        s.client_deframer.pendingBytes(),
        s.on_done_count,
        s.cleanup_ran,
        s.final_status
    };
}

RetryBidiClient::RetryBidiClient(int max_attempts) : max_attempts_(max_attempts) {}

RetryBidiResult RetryBidiClient::execute(const AttemptFn& attempt_fn) const
{
    RetryBidiResult out;
    for (int attempt = 1; attempt <= std::max(1, max_attempts_); ++attempt) {
        out.attempts = attempt;
        bool headers_received = false;
        std::string reply;
        const LabStatusCode st = attempt_fn(attempt, headers_received, reply);

        if (headers_received) {
            out.committed_on_headers = true;
        }
        if (st == LabStatusCode::kOk) {
            out.final_status = LabStatusCode::kOk;
            out.reply = std::move(reply);
            return out;
        }
        // 核心提交边界：收到响应头后绝不重试；只有头前 UNAVAILABLE 才允许重试。
        if (out.committed_on_headers || st != LabStatusCode::kUnavailable || attempt >= max_attempts_) {
            out.final_status = st;
            return out;
        }
    }
    return out;
}
