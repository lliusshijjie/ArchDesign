#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// 对齐 gRPC chttp2 flow_control.cc 与 RFC 9113 第 5.2 / 6.9 节：
// 单条 TCP 连接同时受 Connection 级窗口（stream 0）与 Stream 级窗口双重约束。
struct FlowControlConfig {
    int64_t initial_conn_window = 512;
    int64_t initial_stream_window = 128;
    size_t max_frame_size = 64;
    size_t max_send_buffer_bytes = 192;
    // 累计消费达到阈值才发送 WINDOW_UPDATE，避免每读 1 字节就刷控制帧。
    int64_t stream_announce_threshold = 64;
    int64_t conn_announce_threshold = 64;
};

enum class EnqueueResult {
    kOk,
    kBackpressureFull,
    kStreamNotFound
};

enum class WindowUpdateResult {
    kOk,
    kFlowControlErrorZeroIncrement,
    kFlowControlErrorOverflow,
    kStreamNotFound
};

const char* windowUpdateResultName(WindowUpdateResult r);

struct FlowStreamStats {
    uint32_t stream_id = 0;
    int64_t send_window = 0;
    size_t send_buf_bytes = 0;
    size_t peak_send_buf_bytes = 0;
    size_t recv_buf_bytes = 0;
    size_t total_bytes_sent = 0;
    size_t total_bytes_consumed = 0;
    size_t data_frames_sent = 0;
    size_t stream_window_updates_sent = 0;
    size_t stalled_on_stream_window = 0;
    size_t stalled_on_conn_window = 0;
};

class FlowControlTransport {
public:
    explicit FlowControlTransport(FlowControlConfig cfg = FlowControlConfig{});

    void openStream(uint32_t stream_id);
    // 写入有界发送缓冲区；超限立即返回 kBackpressureFull（体现写端背压而非无限堆涨）。
    EnqueueResult enqueueWrite(uint32_t stream_id, std::string_view bytes);

    // 尝试将所有有待发数据的流按 min(pending, max_frame_size, stream_win, conn_win) 切成 DATA 帧发出。
    // 返回本轮实际发出的总字节数。
    size_t pumpTransmit();

    // 读端应用消费至多 max_bytes 字节；当累计消费跨过阈值时，自动回发 WINDOW_UPDATE(stream) 与 WINDOW_UPDATE(0)。
    std::string consumeRecv(uint32_t stream_id, size_t max_bytes);

    // 手动注入或检验 WINDOW_UPDATE（stream_id == 0 表示连接级窗口）。
    WindowUpdateResult applyWindowUpdate(uint32_t stream_id, uint32_t increment);

    int64_t connSendWindow() const { return conn_send_window_; }
    size_t connWindowUpdatesSent() const { return conn_window_updates_sent_; }
    FlowStreamStats streamStats(uint32_t stream_id) const;

private:
    static constexpr int64_t kMaxHttp2Window = 0x7FFFFFFFLL;

    struct StreamSlot {
        int64_t send_window = 0;
        int64_t recv_unannounced = 0;
        std::string send_buf;
        std::string recv_buf;
        size_t peak_send_buf = 0;
        size_t total_sent = 0;
        size_t total_consumed = 0;
        size_t data_frames_sent = 0;
        size_t window_updates_sent = 0;
        size_t stalled_on_stream_window = 0;
        size_t stalled_on_conn_window = 0;
    };

    FlowControlConfig cfg_;
    int64_t conn_send_window_ = 0;
    int64_t conn_recv_unannounced_ = 0;
    size_t conn_window_updates_sent_ = 0;
    std::map<uint32_t, StreamSlot> streams_;
};
