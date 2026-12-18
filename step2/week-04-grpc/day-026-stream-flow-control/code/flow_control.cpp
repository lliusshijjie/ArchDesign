#include "flow_control.hpp"

#include <algorithm>
#include <stdexcept>

const char* windowUpdateResultName(WindowUpdateResult r)
{
    switch (r) {
    case WindowUpdateResult::kOk:
        return "OK";
    case WindowUpdateResult::kFlowControlErrorZeroIncrement:
        return "FLOW_CONTROL_ERROR(zero_increment)";
    case WindowUpdateResult::kFlowControlErrorOverflow:
        return "FLOW_CONTROL_ERROR(window_overflow)";
    case WindowUpdateResult::kStreamNotFound:
        return "STREAM_NOT_FOUND";
    }
    return "UNKNOWN";
}

FlowControlTransport::FlowControlTransport(FlowControlConfig cfg)
    : cfg_(cfg), conn_send_window_(cfg.initial_conn_window) {}

void FlowControlTransport::openStream(uint32_t stream_id)
{
    StreamSlot slot;
    slot.send_window = cfg_.initial_stream_window;
    streams_.insert_or_assign(stream_id, std::move(slot));
}

EnqueueResult FlowControlTransport::enqueueWrite(uint32_t stream_id, std::string_view bytes)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        return EnqueueResult::kStreamNotFound;
    }
    StreamSlot& s = it->second;
    if (s.send_buf.size() + bytes.size() > cfg_.max_send_buffer_bytes) {
        return EnqueueResult::kBackpressureFull;
    }
    s.send_buf.append(bytes);
    s.peak_send_buf = std::max(s.peak_send_buf, s.send_buf.size());
    return EnqueueResult::kOk;
}

size_t FlowControlTransport::pumpTransmit()
{
    size_t total_emitted = 0;
    bool progress = true;

    while (progress) {
        progress = false;
        for (auto& [stream_id, s] : streams_) {
            (void)stream_id;
            if (s.send_buf.empty()) {
                continue;
            }
            if (s.send_window <= 0) {
                ++s.stalled_on_stream_window;
                continue;
            }
            if (conn_send_window_ <= 0) {
                ++s.stalled_on_conn_window;
                continue;
            }

            const int64_t quota = std::min<int64_t>({
                static_cast<int64_t>(s.send_buf.size()),
                static_cast<int64_t>(cfg_.max_frame_size),
                s.send_window,
                conn_send_window_
            });
            if (quota <= 0) {
                continue;
            }

            const size_t chunk = static_cast<size_t>(quota);
            s.recv_buf.append(s.send_buf.data(), chunk);
            s.send_buf.erase(0, chunk);

            s.send_window -= quota;
            conn_send_window_ -= quota;
            s.total_sent += chunk;
            ++s.data_frames_sent;
            total_emitted += chunk;
            progress = true;
        }
    }
    return total_emitted;
}

std::string FlowControlTransport::consumeRecv(uint32_t stream_id, size_t max_bytes)
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end() || max_bytes == 0 || it->second.recv_buf.empty()) {
        return {};
    }
    StreamSlot& s = it->second;
    const size_t take = std::min(max_bytes, s.recv_buf.size());
    std::string out = s.recv_buf.substr(0, take);
    s.recv_buf.erase(0, take);

    s.total_consumed += take;
    s.recv_unannounced += static_cast<int64_t>(take);
    conn_recv_unannounced_ += static_cast<int64_t>(take);

    // 只有累计消费达到阈值才回发 WINDOW_UPDATE，模拟 chttp2 flow_control.cc 的合并通告策略。
    if (s.recv_unannounced >= cfg_.stream_announce_threshold) {
        const uint32_t inc = static_cast<uint32_t>(s.recv_unannounced);
        s.recv_unannounced = 0;
        applyWindowUpdate(stream_id, inc);
        ++s.window_updates_sent;
    }
    if (conn_recv_unannounced_ >= cfg_.conn_announce_threshold) {
        const uint32_t inc = static_cast<uint32_t>(conn_recv_unannounced_);
        conn_recv_unannounced_ = 0;
        applyWindowUpdate(0, inc);
        ++conn_window_updates_sent_;
    }
    return out;
}

WindowUpdateResult FlowControlTransport::applyWindowUpdate(uint32_t stream_id, uint32_t increment)
{
    if (increment == 0) {
        return WindowUpdateResult::kFlowControlErrorZeroIncrement;
    }
    if (stream_id == 0) {
        if (conn_send_window_ + static_cast<int64_t>(increment) > kMaxHttp2Window) {
            return WindowUpdateResult::kFlowControlErrorOverflow;
        }
        conn_send_window_ += static_cast<int64_t>(increment);
        return WindowUpdateResult::kOk;
    }
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        return WindowUpdateResult::kStreamNotFound;
    }
    if (it->second.send_window + static_cast<int64_t>(increment) > kMaxHttp2Window) {
        return WindowUpdateResult::kFlowControlErrorOverflow;
    }
    it->second.send_window += static_cast<int64_t>(increment);
    return WindowUpdateResult::kOk;
}

FlowStreamStats FlowControlTransport::streamStats(uint32_t stream_id) const
{
    auto it = streams_.find(stream_id);
    if (it == streams_.end()) {
        throw std::runtime_error("stream not found");
    }
    const StreamSlot& s = it->second;
    return FlowStreamStats{
        stream_id,
        s.send_window,
        s.send_buf.size(),
        s.peak_send_buf,
        s.recv_buf.size(),
        s.total_sent,
        s.total_consumed,
        s.data_frames_sent,
        s.window_updates_sent,
        s.stalled_on_stream_window,
        s.stalled_on_conn_window
    };
}
