#include "lab_framing.hpp"

#include <algorithm>

std::string encodeLabLpm(std::string_view message)
{
    const uint32_t len = static_cast<uint32_t>(message.size());
    std::string out;
    out.reserve(5 + message.size());
    out.push_back('\x00');
    out.push_back(static_cast<char>((len >> 24) & 0xFF));
    out.push_back(static_cast<char>((len >> 16) & 0xFF));
    out.push_back(static_cast<char>((len >> 8) & 0xFF));
    out.push_back(static_cast<char>(len & 0xFF));
    out.append(message);
    return out;
}

std::string encodeLabHttp2Frame(const LabHttp2Frame& frame)
{
    const uint32_t len = static_cast<uint32_t>(frame.payload.size());
    const uint32_t sid = frame.stream_id & 0x7FFFFFFFU;
    std::string out;
    out.reserve(9 + frame.payload.size());
    out.push_back(static_cast<char>((len >> 16) & 0xFF));
    out.push_back(static_cast<char>((len >> 8) & 0xFF));
    out.push_back(static_cast<char>(len & 0xFF));
    out.push_back(static_cast<char>(static_cast<uint8_t>(frame.type)));
    out.push_back(static_cast<char>(frame.flags));
    out.push_back(static_cast<char>((sid >> 24) & 0xFF));
    out.push_back(static_cast<char>((sid >> 16) & 0xFF));
    out.push_back(static_cast<char>((sid >> 8) & 0xFF));
    out.push_back(static_cast<char>(sid & 0xFF));
    out.append(frame.payload);
    return out;
}

bool decodeLabHttp2Frame(std::string_view wire, LabHttp2Frame& out)
{
    if (wire.size() < 9) {
        return false;
    }
    const auto u = [&](size_t idx) { return static_cast<uint8_t>(wire[idx]); };
    const uint32_t len = (static_cast<uint32_t>(u(0)) << 16) |
                         (static_cast<uint32_t>(u(1)) << 8) |
                         static_cast<uint32_t>(u(2));
    if (wire.size() != 9 + len) {
        return false;
    }
    out.type = static_cast<LabFrameType>(u(3));
    out.flags = u(4);
    out.stream_id = ((static_cast<uint32_t>(u(5)) & 0x7FU) << 24) |
                    (static_cast<uint32_t>(u(6)) << 16) |
                    (static_cast<uint32_t>(u(7)) << 8) |
                    static_cast<uint32_t>(u(8));
    out.payload.assign(wire.data() + 9, len);
    return true;
}

StreamLpmDeframer::StreamLpmDeframer(size_t max_message_bytes)
    : max_message_bytes_(max_message_bytes) {}

bool StreamLpmDeframer::feed(std::string_view bytes)
{
    if (error_) {
        return false;
    }
    size_t off = 0;
    while (off < bytes.size()) {
        if (!reading_payload_) {
            const size_t take = std::min(size_t{5} - header_len_, bytes.size() - off);
            for (size_t i = 0; i < take; ++i) {
                header_buf_[header_len_ + i] = static_cast<uint8_t>(bytes[off + i]);
            }
            header_len_ += take;
            off += take;
            if (header_len_ == 5) {
                const uint8_t flag = header_buf_[0];
                const uint32_t msg_len =
                    (static_cast<uint32_t>(header_buf_[1]) << 24) |
                    (static_cast<uint32_t>(header_buf_[2]) << 16) |
                    (static_cast<uint32_t>(header_buf_[3]) << 8) |
                    static_cast<uint32_t>(header_buf_[4]);
                header_len_ = 0;
                if (flag > 1) {
                    error_ = true;
                    error_text_ = "invalid LPM compressed flag";
                    return false;
                }
                if (msg_len > max_message_bytes_) {
                    error_ = true;
                    error_text_ = "RESOURCE_EXHAUSTED: LPM length exceeds limit";
                    return false;
                }
                if (msg_len == 0) {
                    messages_.emplace_back();
                    ++total_decoded_;
                } else {
                    expected_len_ = msg_len;
                    payload_buf_.clear();
                    payload_buf_.reserve(expected_len_);
                    reading_payload_ = true;
                }
            }
        } else {
            const size_t take = std::min(expected_len_ - payload_buf_.size(), bytes.size() - off);
            payload_buf_.append(bytes.data() + off, take);
            off += take;
            if (payload_buf_.size() == expected_len_) {
                messages_.push_back(std::move(payload_buf_));
                ++total_decoded_;
                payload_buf_.clear();
                expected_len_ = 0;
                reading_payload_ = false;
            }
        }
    }
    return true;
}

bool StreamLpmDeframer::onEndStream()
{
    if (error_) {
        return false;
    }
    if (header_len_ > 0 || reading_payload_) {
        error_ = true;
        error_text_ = "INTERNAL: truncated LPM at END_STREAM";
        return false;
    }
    return true;
}

bool StreamLpmDeframer::popMessage(std::string& out_message)
{
    if (messages_.empty()) {
        return false;
    }
    out_message = std::move(messages_.front());
    messages_.pop_front();
    return true;
}
