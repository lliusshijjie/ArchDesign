#pragma once

#include "lab_framing.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

enum class LabStatusCode : int {
    kOk = 0,
    kCancelled = 1,
    kDeadlineExceeded = 4,
    kResourceExhausted = 8,
    kInternal = 13,
    kUnavailable = 14
};

const char* labStatusName(LabStatusCode code);

enum class LabStreamState {
    kOpen,
    kHalfClosedLocal,
    kClosed
};

enum class SendResult {
    kOk,
    kBackpressureFull,
    kStreamClosed
};

struct EndpointConfig {
    int64_t initial_conn_window = 512;
    int64_t initial_stream_window = 96;
    size_t max_frame_size = 20;
    size_t max_send_buffer_bytes = 128;
    int64_t window_announce_threshold = 48;
};

struct StreamSnapshot {
    uint32_t stream_id = 0;
    LabStreamState state = LabStreamState::kOpen;
    bool initial_headers_sent = false;
    bool client_half_closed = false;
    bool server_finished = false;
    size_t s2c_send_buf_bytes = 0;
    size_t peak_s2c_send_buf_bytes = 0;
    int64_t s2c_send_window = 0;
    size_t data_frames_sent = 0;
    size_t window_updates_sent = 0;
    size_t stalled_on_window = 0;
    size_t lpm_messages_delivered = 0;
    size_t pending_lpm_bytes = 0;
    int on_done_count = 0;
    bool cleanup_ran = false;
    LabStatusCode final_status = LabStatusCode::kOk;
};

// 组合 LPM/HTTP2 成帧、半关闭与终态、双层流控窗口、Deadline 超时与 Cancel 清理的双向流端点。
class BudgetedHttp2Endpoint {
public:
    using Clock = std::chrono::steady_clock;

    explicit BudgetedHttp2Endpoint(EndpointConfig cfg = EndpointConfig{});

    void openStream(uint32_t stream_id,
                    std::chrono::milliseconds deadline_budget,
                    std::function<void(LabStatusCode)> on_done = {},
                    std::function<void()> cleanup_hook = {});

    // 客户端上行：按 LPM + HTTP/2 DATA 帧送往服务端。
    SendResult clientSendMessage(uint32_t stream_id, const std::string& msg);
    bool clientHalfClose(uint32_t stream_id);
    bool serverRecvMessage(uint32_t stream_id, std::string& out_msg);
    bool serverSawClientEof(uint32_t stream_id) const;

    // 服务端下行：发送初始响应头、受双层流控和有界写缓冲约束的 LPM 消息，以及最终 TRAILING HEADERS。
    bool serverSendInitialHeaders(uint32_t stream_id);
    SendResult serverSendMessage(uint32_t stream_id, const std::string& msg);
    bool serverFinish(uint32_t stream_id, LabStatusCode status);

    // 推进所有流在当前窗口配额内切分为 HTTP/2 DATA 帧写入对端接收缓冲。
    size_t pumpServerToClient();

    // 客户端读端消费至多 max_wire_bytes 字节（模拟快读/慢读），跨过阈值时回发 WINDOW_UPDATE，并推进 LPM 解帧。
    size_t clientConsumeWire(uint32_t stream_id, size_t max_wire_bytes);
    bool clientPopMessage(uint32_t stream_id, std::string& out_msg);

    // 超时巡检与显式取消：发 RST_STREAM、立即释放滞留写缓冲、执行清理并单次触发 OnDone。
    size_t checkDeadlines();
    bool cancelStream(uint32_t stream_id, LabStatusCode reason = LabStatusCode::kCancelled);

    int64_t connSendWindow() const { return conn_s2c_window_; }
    size_t rstFramesSent() const { return rst_frames_sent_; }
    StreamSnapshot snapshot(uint32_t stream_id) const;

private:
    struct Stream {
        uint32_t id = 0;
        LabStreamState state = LabStreamState::kOpen;
        Clock::time_point deadline;
        bool initial_headers_sent = false;
        bool client_half_closed = false;
        bool server_finished = false;
        bool terminated_by_reset = false;
        LabStatusCode final_status = LabStatusCode::kOk;

        // 上行（c2s）：用于双向流请求与半关闭验证。
        StreamLpmDeframer server_deframer;

        // 下行（s2c）：受双层流控窗口与有界写缓冲约束。
        int64_t s2c_window = 0;
        int64_t s2c_recv_unannounced = 0;
        std::string s2c_send_buf;
        size_t peak_s2c_send_buf = 0;
        std::string s2c_wire_recv_buf;
        StreamLpmDeframer client_deframer;

        size_t data_frames_sent = 0;
        size_t window_updates_sent = 0;
        size_t stalled_on_window = 0;

        std::function<void(LabStatusCode)> on_done;
        std::function<void()> cleanup_hook;
        int on_done_count = 0;
        bool cleanup_ran = false;
    };

    void flushConnectionWindowUpdate();
    void runCleanupOnce(Stream& s);
    void fireOnDoneOnce(Stream& s);
    void tryCompleteClientAfterDrain(Stream& s);

    EndpointConfig cfg_;
    int64_t conn_s2c_window_ = 0;
    int64_t conn_s2c_unannounced_ = 0;
    size_t rst_frames_sent_ = 0;
    std::map<uint32_t, Stream> streams_;
};

// 将重试提交边界（Day 27）接到有预算的双向端点前：响应头前 UNAVAILABLE 允许重试，响应头后立刻提交。
struct RetryBidiResult {
    int attempts = 0;
    bool committed_on_headers = false;
    LabStatusCode final_status = LabStatusCode::kOk;
    std::string reply;
};

class RetryBidiClient {
public:
    using AttemptFn = std::function<LabStatusCode(int attempt, bool& out_headers_received, std::string& out_reply)>;

    explicit RetryBidiClient(int max_attempts = 3);
    RetryBidiResult execute(const AttemptFn& attempt_fn) const;

private:
    int max_attempts_ = 3;
};
