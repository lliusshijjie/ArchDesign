#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

// 对齐 RFC 9113 与 gRPC over HTTP/2 的流状态机：
// OPEN -> (client DATA END_STREAM) -> HALF_CLOSED_LOCAL / HALF_CLOSED_REMOTE
// -> (server TRAILING HEADERS END_STREAM) -> CLOSED
enum class StreamState {
    kIdle,
    kOpen,
    kHalfClosedLocal,
    kHalfClosedRemote,
    kClosed
};

const char* streamStateName(StreamState s);

enum class GrpcStatusCode : int {
    kOk = 0,
    kInvalidArgument = 3,
    kFailedPrecondition = 9,
    kInternal = 13,
    kUnauthenticated = 16
};

const char* grpcStatusName(GrpcStatusCode code);

struct GrpcStatus {
    GrpcStatusCode code = GrpcStatusCode::kOk;
    std::string message;
};

using Metadata = std::map<std::string, std::string>;

enum class WireFrameKind {
    kRequestHeaders,
    kResponseInitialHeaders,
    kClientData,
    kClientDataEndStream,
    kServerData,
    kServerTrailingHeadersEndStream
};

const char* wireFrameKindName(WireFrameKind kind);

struct WireFrameRecord {
    uint64_t seq = 0;
    WireFrameKind kind;
    bool end_stream = false;
    std::string summary;
};

// 模拟 gRPC 单条双向流上的半关闭与终态状态机（对应 chttp2 frame_data.cc + surface/call.cc）。
class HalfCloseChannel {
public:
    explicit HalfCloseChannel(uint32_t stream_id = 1);

    // 客户端开启流并发送初始 HEADERS。
    bool clientOpen(const Metadata& request_headers);
    // 客户端发送一条消息；半关闭或服务端已终结时返回 false。
    bool clientWrite(const std::string& payload);
    // 客户端调用 StartWritesDone()：发送带 END_STREAM 的空 DATA 帧，进入 HALF_CLOSED_LOCAL。
    bool clientWritesDone();
    // 客户端读取服务端下行消息；若下行队列已空且收到 TRAILING HEADERS，则返回 false（EOF）。
    bool clientRead(std::string& out_payload);
    // 客户端读取最终状态：仅在已收到 TRAILING HEADERS(END_STREAM) 后返回 true。
    bool clientFinishStatus(GrpcStatus& out_status, Metadata& out_trailing);

    // 服务端读取客户端上行消息；客户端半关闭且上行队列排空时返回 false（EOF）。
    bool serverRead(std::string& out_payload);
    // 服务端显式发送初始响应头（若省略，首次 serverWrite 会隐式发送）。
    bool serverSendInitialMetadata(const Metadata& initial_metadata);
    // 服务端发送响应消息；即便客户端已 HALF_CLOSED_REMOTE，下行写端仍然完全可用。
    bool serverWrite(const std::string& payload);
    // 服务端发送 TRAILING HEADERS(END_STREAM, grpc-status, grpc-message) 收口整条流。
    // 若在此前未发过初始头和 DATA，即构成 gRPC Trailers-Only 响应。
    bool serverFinish(const GrpcStatus& status, const Metadata& trailing_metadata = {});

    StreamState clientState() const { return client_state_; }
    StreamState serverState() const { return server_state_; }
    bool trailersOnly() const { return trailers_only_; }
    bool initialMetadataReceived() const { return initial_headers_sent_; }
    const Metadata& requestMetadata() const { return req_metadata_; }
    const Metadata& responseInitialMetadata() const { return resp_initial_metadata_; }
    const std::vector<WireFrameRecord>& wireLog() const { return wire_log_; }

private:
    void appendWire(WireFrameKind kind, bool end_stream, std::string summary);

    uint32_t stream_id_ = 1;
    uint64_t next_seq_ = 1;
    StreamState client_state_ = StreamState::kIdle;
    StreamState server_state_ = StreamState::kIdle;

    Metadata req_metadata_;
    Metadata resp_initial_metadata_;
    Metadata resp_trailing_metadata_;
    bool initial_headers_sent_ = false;
    bool client_writes_done_ = false;
    bool server_finished_ = false;
    bool trailers_only_ = false;
    GrpcStatus final_status_;

    std::deque<std::string> c2s_queue_;
    std::deque<std::string> s2c_queue_;
    std::vector<WireFrameRecord> wire_log_;
};
