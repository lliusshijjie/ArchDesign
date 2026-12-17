#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// 确定性游程压缩（模拟 gRPC grpc-encoding: x-rle），用于验证 LPM Compressed-Flag=1。
std::string rleCompress(std::string_view input);
bool rleDecompress(std::string_view compressed, size_t max_output_bytes, std::string& output);

enum class LpmStatus {
    kOk,
    kResourceExhausted,
    kInternalInvalidFlag,
    kInternalCompressionUnsupported,
    kInternalDecompressFailed,
    kInternalTruncatedMessage
};

const char* lpmStatusName(LpmStatus status);

struct LpmConfig {
    size_t max_message_bytes = 64 * 1024;
    bool compression_enabled = true;
};

// 编码为 gRPC Length-Prefixed Message：1B Compressed-Flag + 4B 大端长度 + 消息体。
std::string encodeLpm(std::string_view payload, bool compress = false);

// 流式 LPM 解帧器：逐字节消费来自一个或多个 HTTP/2 DATA 帧的拼接字节。
class LpmDeframer {
public:
    explicit LpmDeframer(LpmConfig config = LpmConfig{});

    LpmStatus feedBytes(const uint8_t* data, size_t len);
    LpmStatus onEndStream();

    LpmStatus status() const { return status_; }
    const std::vector<std::string>& messages() const { return messages_; }
    size_t bytesFed() const { return bytes_fed_; }
    size_t messagesEmitted() const { return messages_.size(); }
    size_t compressedMessages() const { return compressed_messages_; }
    size_t pendingHeaderBytes() const { return header_len_; }
    size_t pendingPayloadBytes() const { return payload_buf_.size(); }
    size_t totalPendingBytes() const { return header_len_ + payload_buf_.size(); }
    size_t peakBufferedBytes() const { return peak_buffered_bytes_; }

private:
    enum class State {
        kReadingHeader,
        kReadingPayload
    };

    LpmStatus fail(LpmStatus code);
    void updatePeak();

    LpmConfig config_;
    State state_ = State::kReadingHeader;
    LpmStatus status_ = LpmStatus::kOk;
    uint8_t header_buf_[5]{};
    size_t header_len_ = 0;
    bool current_compressed_ = false;
    size_t expected_len_ = 0;
    std::string payload_buf_;
    std::vector<std::string> messages_;
    size_t bytes_fed_ = 0;
    size_t compressed_messages_ = 0;
    size_t peak_buffered_bytes_ = 0;
};
