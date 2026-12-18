#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

// 精简版 gRPC 5B LPM + HTTP/2 9B 帧编解码，服务于 Day 28 综合双向流运行时。
enum class LabFrameType : uint8_t {
    kData = 0x00,
    kHeaders = 0x01,
    kRstStream = 0x03,
    kWindowUpdate = 0x08
};

namespace lab_flags {
constexpr uint8_t kNone = 0x00;
constexpr uint8_t kEndStream = 0x01;
constexpr uint8_t kEndHeaders = 0x04;
}  // namespace lab_flags

struct LabHttp2Frame {
    LabFrameType type = LabFrameType::kData;
    uint8_t flags = lab_flags::kNone;
    uint32_t stream_id = 0;
    std::string payload;
};

std::string encodeLabLpm(std::string_view message);
std::string encodeLabHttp2Frame(const LabHttp2Frame& frame);
bool decodeLabHttp2Frame(std::string_view wire, LabHttp2Frame& out);

class StreamLpmDeframer {
public:
    explicit StreamLpmDeframer(size_t max_message_bytes = 64 * 1024);

    bool feed(std::string_view bytes);
    bool onEndStream();
    bool popMessage(std::string& out_message);

    bool hasError() const { return error_; }
    const std::string& errorText() const { return error_text_; }
    size_t pendingBytes() const { return header_len_ + payload_buf_.size(); }
    size_t queuedMessages() const { return messages_.size(); }
    size_t totalDecoded() const { return total_decoded_; }

private:
    size_t max_message_bytes_ = 64 * 1024;
    bool reading_payload_ = false;
    uint8_t header_buf_[5]{};
    size_t header_len_ = 0;
    size_t expected_len_ = 0;
    std::string payload_buf_;
    std::deque<std::string> messages_;
    size_t total_decoded_ = 0;
    bool error_ = false;
    std::string error_text_;
};
