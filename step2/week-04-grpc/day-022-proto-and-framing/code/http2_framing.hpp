#pragma once

#include "grpc_lpm.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

enum class Http2FrameType : uint8_t {
    kData = 0x00,
    kHeaders = 0x01,
    kRstStream = 0x03,
    kSettings = 0x04
};

namespace http2_flags {
constexpr uint8_t kNone = 0x00;
constexpr uint8_t kEndStream = 0x01;
constexpr uint8_t kEndHeaders = 0x04;
constexpr uint8_t kPadded = 0x08;
}  // namespace http2_flags

// 按 RFC 9113 编码单帧：9 字节帧头（24b Length + 8b Type + 8b Flags + 31b StreamID）+ 载荷（可选 PADDED）。
std::string encodeHttp2Frame(Http2FrameType type,
                             uint8_t flags,
                             uint32_t stream_id,
                             std::string_view payload,
                             uint8_t pad_length = 0);

// 把上层 LPM 字节流按 max_frame_size 切片为一个或多个 HTTP/2 DATA 帧；仅最后一帧携带 END_STREAM。
std::vector<std::string> sliceIntoDataFrames(uint32_t stream_id,
                                             std::string_view lpm_bytes,
                                             size_t max_frame_size,
                                             bool end_stream);

struct FrameTrace {
    size_t frame_index = 0;
    uint32_t stream_id = 0;
    uint8_t type = 0;
    uint8_t flags = 0;
    size_t wire_payload_len = 0;
    size_t unpadded_len = 0;
    bool end_stream = false;
    size_t stream_messages_after = 0;
    size_t stream_pending_after = 0;
    LpmStatus stream_status = LpmStatus::kOk;
};

struct Http2StreamState {
    explicit Http2StreamState(LpmConfig cfg = LpmConfig{}) : deframer(cfg) {}

    LpmDeframer deframer;
    bool end_stream_seen = false;
};

// HTTP/2 连接级解复用器：从任意 TCP 读片段重组 9 字节帧头与帧体，再按 stream_id 路由给各自的 LpmDeframer。
class Http2ConnectionDemuxer {
public:
    Http2ConnectionDemuxer(size_t max_frame_size = 16384, LpmConfig default_lpm_config = LpmConfig{});

    void configureStream(uint32_t stream_id, LpmConfig config);
    bool feedBytes(const uint8_t* data, size_t len, std::string& transport_err);

    const Http2StreamState* findStream(uint32_t stream_id) const;
    const std::vector<FrameTrace>& traces() const { return traces_; }
    size_t framesDecoded() const { return frames_decoded_; }

private:
    enum class ParseState {
        kReadingFrameHeader,
        kReadingFramePayload
    };

    bool dispatchFrame(uint32_t frame_len,
                       uint8_t type,
                       uint8_t flags,
                       uint32_t stream_id,
                       const std::string& body,
                       std::string& transport_err);

    size_t max_frame_size_ = 16384;
    LpmConfig default_lpm_config_;
    ParseState state_ = ParseState::kReadingFrameHeader;
    uint8_t hdr_buf_[9]{};
    size_t hdr_len_ = 0;
    uint32_t cur_len_ = 0;
    uint8_t cur_type_ = 0;
    uint8_t cur_flags_ = 0;
    uint32_t cur_stream_id_ = 0;
    std::string body_buf_;

    std::map<uint32_t, Http2StreamState> streams_;
    std::vector<FrameTrace> traces_;
    size_t frames_decoded_ = 0;
};
