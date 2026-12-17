#include "grpc_lpm.hpp"

#include <algorithm>

std::string rleCompress(std::string_view input)
{
    std::string out;
    size_t i = 0;
    while (i < input.size()) {
        const char ch = input[i];
        size_t run = 1;
        while (i + run < input.size() && input[i + run] == ch && run < 255) {
            ++run;
        }
        out.push_back(static_cast<char>(static_cast<uint8_t>(run)));
        out.push_back(ch);
        i += run;
    }
    return out;
}

bool rleDecompress(std::string_view compressed, size_t max_output_bytes, std::string& output)
{
    output.clear();
    if (compressed.size() % 2 != 0) {
        return false;
    }
    for (size_t i = 0; i < compressed.size(); i += 2) {
        const uint8_t count = static_cast<uint8_t>(compressed[i]);
        const char ch = compressed[i + 1];
        if (count == 0 || output.size() + count > max_output_bytes) {
            output.clear();
            return false;
        }
        output.append(count, ch);
    }
    return true;
}

const char* lpmStatusName(LpmStatus status)
{
    switch (status) {
    case LpmStatus::kOk:
        return "OK";
    case LpmStatus::kResourceExhausted:
        return "RESOURCE_EXHAUSTED";
    case LpmStatus::kInternalInvalidFlag:
        return "INTERNAL(invalid_compressed_flag)";
    case LpmStatus::kInternalCompressionUnsupported:
        return "INTERNAL(compression_not_negotiated)";
    case LpmStatus::kInternalDecompressFailed:
        return "INTERNAL(decompress_failed)";
    case LpmStatus::kInternalTruncatedMessage:
        return "INTERNAL(truncated_lpm_at_end_stream)";
    }
    return "UNKNOWN";
}

std::string encodeLpm(std::string_view payload, bool compress)
{
    std::string body = compress ? rleCompress(payload) : std::string(payload);
    const uint32_t len = static_cast<uint32_t>(body.size());

    std::string out;
    out.reserve(5 + body.size());
    out.push_back(compress ? '\x01' : '\x00');
    out.push_back(static_cast<char>((len >> 24) & 0xFF));
    out.push_back(static_cast<char>((len >> 16) & 0xFF));
    out.push_back(static_cast<char>((len >> 8) & 0xFF));
    out.push_back(static_cast<char>(len & 0xFF));
    out.append(body);
    return out;
}

LpmDeframer::LpmDeframer(LpmConfig config) : config_(config) {}

LpmStatus LpmDeframer::fail(LpmStatus code)
{
    status_ = code;
    return status_;
}

void LpmDeframer::updatePeak()
{
    peak_buffered_bytes_ = std::max(peak_buffered_bytes_, totalPendingBytes());
}

LpmStatus LpmDeframer::feedBytes(const uint8_t* data, size_t len)
{
    if (status_ != LpmStatus::kOk) {
        return status_;
    }
    bytes_fed_ += len;

    size_t offset = 0;
    while (offset < len) {
        if (state_ == State::kReadingHeader) {
            const size_t take = std::min(size_t{5} - header_len_, len - offset);
            for (size_t i = 0; i < take; ++i) {
                header_buf_[header_len_ + i] = data[offset + i];
            }
            header_len_ += take;
            offset += take;
            updatePeak();

            if (header_len_ == 5) {
                const uint8_t flag = header_buf_[0];
                const uint32_t msg_len =
                    (static_cast<uint32_t>(header_buf_[1]) << 24) |
                    (static_cast<uint32_t>(header_buf_[2]) << 16) |
                    (static_cast<uint32_t>(header_buf_[3]) << 8) |
                    static_cast<uint32_t>(header_buf_[4]);

                if (flag > 1) {
                    return fail(LpmStatus::kInternalInvalidFlag);
                }
                if (flag == 1 && !config_.compression_enabled) {
                    return fail(LpmStatus::kInternalCompressionUnsupported);
                }
                if (msg_len > config_.max_message_bytes) {
                    return fail(LpmStatus::kResourceExhausted);
                }

                // 长度头已被解析；如果是 0 字节消息（如全默认字段的 proto3），必须立刻交付，不能挂在等负载状态。
                header_len_ = 0;
                if (msg_len == 0) {
                    messages_.emplace_back();
                    if (flag == 1) {
                        ++compressed_messages_;
                    }
                } else {
                    current_compressed_ = (flag == 1);
                    expected_len_ = msg_len;
                    payload_buf_.clear();
                    payload_buf_.reserve(expected_len_);
                    state_ = State::kReadingPayload;
                }
            }
        } else {
            const size_t take = std::min(expected_len_ - payload_buf_.size(), len - offset);
            payload_buf_.append(reinterpret_cast<const char*>(data + offset), take);
            offset += take;
            updatePeak();

            if (payload_buf_.size() == expected_len_) {
                if (current_compressed_) {
                    std::string decompressed;
                    if (!rleDecompress(payload_buf_, config_.max_message_bytes, decompressed)) {
                        return fail(LpmStatus::kInternalDecompressFailed);
                    }
                    messages_.push_back(std::move(decompressed));
                    ++compressed_messages_;
                } else {
                    messages_.push_back(std::move(payload_buf_));
                }
                payload_buf_.clear();
                expected_len_ = 0;
                current_compressed_ = false;
                state_ = State::kReadingHeader;
            }
        }
    }
    return status_;
}

LpmStatus LpmDeframer::onEndStream()
{
    if (status_ != LpmStatus::kOk) {
        return status_;
    }
    if (header_len_ > 0 || state_ == State::kReadingPayload) {
        return fail(LpmStatus::kInternalTruncatedMessage);
    }
    return LpmStatus::kOk;
}
