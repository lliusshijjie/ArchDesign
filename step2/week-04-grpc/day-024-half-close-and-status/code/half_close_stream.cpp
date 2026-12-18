#include "half_close_stream.hpp"

const char* streamStateName(StreamState s)
{
    switch (s) {
    case StreamState::kIdle:
        return "IDLE";
    case StreamState::kOpen:
        return "OPEN";
    case StreamState::kHalfClosedLocal:
        return "HALF_CLOSED_LOCAL";
    case StreamState::kHalfClosedRemote:
        return "HALF_CLOSED_REMOTE";
    case StreamState::kClosed:
        return "CLOSED";
    }
    return "UNKNOWN";
}

const char* grpcStatusName(GrpcStatusCode code)
{
    switch (code) {
    case GrpcStatusCode::kOk:
        return "OK";
    case GrpcStatusCode::kInvalidArgument:
        return "INVALID_ARGUMENT";
    case GrpcStatusCode::kFailedPrecondition:
        return "FAILED_PRECONDITION";
    case GrpcStatusCode::kInternal:
        return "INTERNAL";
    case GrpcStatusCode::kUnauthenticated:
        return "UNAUTHENTICATED";
    }
    return "UNKNOWN";
}

const char* wireFrameKindName(WireFrameKind kind)
{
    switch (kind) {
    case WireFrameKind::kRequestHeaders:
        return "REQ_HEADERS";
    case WireFrameKind::kResponseInitialHeaders:
        return "RESP_INITIAL_HEADERS";
    case WireFrameKind::kClientData:
        return "CLIENT_DATA";
    case WireFrameKind::kClientDataEndStream:
        return "CLIENT_DATA(END_STREAM)";
    case WireFrameKind::kServerData:
        return "SERVER_DATA";
    case WireFrameKind::kServerTrailingHeadersEndStream:
        return "SERVER_TRAILING_HEADERS(END_STREAM)";
    }
    return "UNKNOWN";
}

HalfCloseChannel::HalfCloseChannel(uint32_t stream_id) : stream_id_(stream_id) {}

void HalfCloseChannel::appendWire(WireFrameKind kind, bool end_stream, std::string summary)
{
    wire_log_.push_back(WireFrameRecord{
        next_seq_++,
        kind,
        end_stream,
        std::move(summary)
    });
}

bool HalfCloseChannel::clientOpen(const Metadata& request_headers)
{
    if (client_state_ != StreamState::kIdle) {
        return false;
    }
    req_metadata_ = request_headers;
    client_state_ = StreamState::kOpen;
    server_state_ = StreamState::kOpen;
    appendWire(WireFrameKind::kRequestHeaders,
               false,
               "stream=" + std::to_string(stream_id_) + " :path=/orders.Batch/Compute");
    return true;
}

bool HalfCloseChannel::clientWrite(const std::string& payload)
{
    // 一旦客户端半关闭（HALF_CLOSED_LOCAL）或服务端已 Finish（CLOSED），禁止再上行写。
    if (client_state_ != StreamState::kOpen || client_writes_done_ || server_finished_) {
        return false;
    }
    c2s_queue_.push_back(payload);
    appendWire(WireFrameKind::kClientData, false, "payload=" + payload);
    return true;
}

bool HalfCloseChannel::clientWritesDone()
{
    if (client_state_ != StreamState::kOpen || client_writes_done_) {
        return false;
    }
    client_writes_done_ = true;
    client_state_ = StreamState::kHalfClosedLocal;
    server_state_ = StreamState::kHalfClosedRemote;
    appendWire(WireFrameKind::kClientDataEndStream, true, "StartWritesDone()");
    return true;
}

bool HalfCloseChannel::serverRead(std::string& out_payload)
{
    if (!c2s_queue_.empty()) {
        out_payload = std::move(c2s_queue_.front());
        c2s_queue_.pop_front();
        return true;
    }
    // 队列排空且对端已发送 END_STREAM（或服务端已提前终结），返回 false 通知应用层上行 EOF。
    return false;
}

bool HalfCloseChannel::serverSendInitialMetadata(const Metadata& initial_metadata)
{
    if (server_finished_ || initial_headers_sent_) {
        return false;
    }
    resp_initial_metadata_ = initial_metadata;
    initial_headers_sent_ = true;
    appendWire(WireFrameKind::kResponseInitialHeaders, false, ":status=200");
    return true;
}

bool HalfCloseChannel::serverWrite(const std::string& payload)
{
    // 关键不变量：即便 server_state_ == kHalfClosedRemote（客户端停写），服务端依然可以持续写回响应！
    if (server_finished_ ||
        (server_state_ != StreamState::kOpen && server_state_ != StreamState::kHalfClosedRemote)) {
        return false;
    }
    if (!initial_headers_sent_) {
        serverSendInitialMetadata({});
    }
    s2c_queue_.push_back(payload);
    appendWire(WireFrameKind::kServerData, false, "payload=" + payload);
    return true;
}

bool HalfCloseChannel::serverFinish(const GrpcStatus& status, const Metadata& trailing_metadata)
{
    if (server_finished_ || server_state_ == StreamState::kIdle) {
        return false;
    }
    server_finished_ = true;
    final_status_ = status;
    resp_trailing_metadata_ = trailing_metadata;
    trailers_only_ = !initial_headers_sent_;

    client_state_ = StreamState::kClosed;
    server_state_ = StreamState::kClosed;

    std::string detail = std::string("grpc-status=") +
                         std::to_string(static_cast<int>(status.code)) +
                         "(" + grpcStatusName(status.code) + ")";
    if (!status.message.empty()) {
        detail += " grpc-message=\"" + status.message + "\"";
    }
    if (trailers_only_) {
        detail += " [Trailers-Only]";
    }
    appendWire(WireFrameKind::kServerTrailingHeadersEndStream, true, std::move(detail));
    return true;
}

bool HalfCloseChannel::clientRead(std::string& out_payload)
{
    // 关键不变量：即便服务端已发 TRAILING HEADERS，客户端必须先排空已到达的 s2c DATA 消息，再看到 EOF。
    if (!s2c_queue_.empty()) {
        out_payload = std::move(s2c_queue_.front());
        s2c_queue_.pop_front();
        return true;
    }
    return false;
}

bool HalfCloseChannel::clientFinishStatus(GrpcStatus& out_status, Metadata& out_trailing)
{
    if (!server_finished_ || !s2c_queue_.empty()) {
        return false;
    }
    out_status = final_status_;
    out_trailing = resp_trailing_metadata_;
    return true;
}
