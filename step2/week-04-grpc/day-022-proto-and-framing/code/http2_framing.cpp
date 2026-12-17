#include "http2_framing.hpp"

#include <algorithm>

std::string encodeHttp2Frame(Http2FrameType type,
                             uint8_t flags,
                             uint32_t stream_id,
                             std::string_view payload,
                             uint8_t pad_length)
{
    const bool padded = (pad_length > 0) || ((flags & http2_flags::kPadded) != 0);
    if (padded) {
        flags |= http2_flags::kPadded;
    }

    const uint32_t body_len = static_cast<uint32_t>(payload.size()) + (padded ? (1U + pad_length) : 0U);
    const uint32_t masked_stream = stream_id & 0x7FFFFFFFU;

    std::string out;
    out.reserve(9 + body_len);
    out.push_back(static_cast<char>((body_len >> 16) & 0xFF));
    out.push_back(static_cast<char>((body_len >> 8) & 0xFF));
    out.push_back(static_cast<char>(body_len & 0xFF));
    out.push_back(static_cast<char>(static_cast<uint8_t>(type)));
    out.push_back(static_cast<char>(flags));
    out.push_back(static_cast<char>((masked_stream >> 24) & 0xFF));
    out.push_back(static_cast<char>((masked_stream >> 16) & 0xFF));
    out.push_back(static_cast<char>((masked_stream >> 8) & 0xFF));
    out.push_back(static_cast<char>(masked_stream & 0xFF));

    if (padded) {
        out.push_back(static_cast<char>(pad_length));
    }
    out.append(payload);
    if (pad_length > 0) {
        out.append(pad_length, '\0');
    }
    return out;
}

std::vector<std::string> sliceIntoDataFrames(uint32_t stream_id,
                                             std::string_view lpm_bytes,
                                             size_t max_frame_size,
                                             bool end_stream)
{
    std::vector<std::string> frames;
    if (lpm_bytes.empty()) {
        const uint8_t flags = end_stream ? http2_flags::kEndStream : http2_flags::kNone;
        frames.push_back(encodeHttp2Frame(Http2FrameType::kData, flags, stream_id, ""));
        return frames;
    }

    size_t offset = 0;
    while (offset < lpm_bytes.size()) {
        const size_t chunk = std::min(max_frame_size, lpm_bytes.size() - offset);
        const bool is_last = (offset + chunk == lpm_bytes.size());
        const uint8_t flags = (end_stream && is_last) ? http2_flags::kEndStream : http2_flags::kNone;
        frames.push_back(encodeHttp2Frame(Http2FrameType::kData,
                                          flags,
                                          stream_id,
                                          lpm_bytes.substr(offset, chunk)));
        offset += chunk;
    }
    return frames;
}

Http2ConnectionDemuxer::Http2ConnectionDemuxer(size_t max_frame_size, LpmConfig default_lpm_config)
    : max_frame_size_(max_frame_size), default_lpm_config_(default_lpm_config) {}

void Http2ConnectionDemuxer::configureStream(uint32_t stream_id, LpmConfig config)
{
    streams_.insert_or_assign(stream_id, Http2StreamState{config});
}

const Http2StreamState* Http2ConnectionDemuxer::findStream(uint32_t stream_id) const
{
    auto it = streams_.find(stream_id);
    return (it == streams_.end()) ? nullptr : &it->second;
}

bool Http2ConnectionDemuxer::feedBytes(const uint8_t* data, size_t len, std::string& transport_err)
{
    transport_err.clear();
    size_t offset = 0;
    while (offset < len) {
        if (state_ == ParseState::kReadingFrameHeader) {
            const size_t take = std::min(size_t{9} - hdr_len_, len - offset);
            for (size_t i = 0; i < take; ++i) {
                hdr_buf_[hdr_len_ + i] = data[offset + i];
            }
            hdr_len_ += take;
            offset += take;

            if (hdr_len_ == 9) {
                cur_len_ = (static_cast<uint32_t>(hdr_buf_[0]) << 16) |
                           (static_cast<uint32_t>(hdr_buf_[1]) << 8) |
                           static_cast<uint32_t>(hdr_buf_[2]);
                cur_type_ = hdr_buf_[3];
                cur_flags_ = hdr_buf_[4];
                cur_stream_id_ = ((static_cast<uint32_t>(hdr_buf_[5]) & 0x7FU) << 24) |
                                 (static_cast<uint32_t>(hdr_buf_[6]) << 16) |
                                 (static_cast<uint32_t>(hdr_buf_[7]) << 8) |
                                 static_cast<uint32_t>(hdr_buf_[8]);
                hdr_len_ = 0;

                if (cur_len_ > max_frame_size_) {
                    transport_err = "FRAME_SIZE_ERROR: HTTP/2 frame length exceeds max_frame_size";
                    return false;
                }

                body_buf_.clear();
                if (cur_len_ == 0) {
                    if (!dispatchFrame(cur_len_, cur_type_, cur_flags_, cur_stream_id_, body_buf_, transport_err)) {
                        return false;
                    }
                } else {
                    body_buf_.reserve(cur_len_);
                    state_ = ParseState::kReadingFramePayload;
                }
            }
        } else {
            const size_t take = std::min(static_cast<size_t>(cur_len_) - body_buf_.size(), len - offset);
            body_buf_.append(reinterpret_cast<const char*>(data + offset), take);
            offset += take;

            if (body_buf_.size() == cur_len_) {
                if (!dispatchFrame(cur_len_, cur_type_, cur_flags_, cur_stream_id_, body_buf_, transport_err)) {
                    return false;
                }
                body_buf_.clear();
                state_ = ParseState::kReadingFrameHeader;
            }
        }
    }
    return true;
}

bool Http2ConnectionDemuxer::dispatchFrame(uint32_t frame_len,
                                           uint8_t type,
                                           uint8_t flags,
                                           uint32_t stream_id,
                                           const std::string& body,
                                           std::string& transport_err)
{
    ++frames_decoded_;
    if (type != static_cast<uint8_t>(Http2FrameType::kData)) {
        return true;
    }
    if (stream_id == 0) {
        transport_err = "PROTOCOL_ERROR: DATA frame on stream 0";
        return false;
    }

    std::string_view payload(body);
    if ((flags & http2_flags::kPadded) != 0) {
        if (payload.empty()) {
            transport_err = "PROTOCOL_ERROR: PADDED DATA frame missing pad_length byte";
            return false;
        }
        const uint8_t pad_len = static_cast<uint8_t>(payload[0]);
        if (static_cast<size_t>(pad_len) + 1 > payload.size()) {
            transport_err = "PROTOCOL_ERROR: PADDED DATA pad_length exceeds frame payload";
            return false;
        }
        payload = payload.substr(1, payload.size() - 1 - pad_len);
    }

    auto [it, inserted] = streams_.try_emplace(stream_id, default_lpm_config_);
    (void)inserted;
    Http2StreamState& stream = it->second;
    if (!payload.empty()) {
        stream.deframer.feedBytes(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    }
    const bool end_stream = (flags & http2_flags::kEndStream) != 0;
    if (end_stream) {
        stream.end_stream_seen = true;
        stream.deframer.onEndStream();
    }

    traces_.push_back(FrameTrace{
        frames_decoded_,
        stream_id,
        type,
        flags,
        frame_len,
        payload.size(),
        end_stream,
        stream.deframer.messagesEmitted(),
        stream.deframer.totalPendingBytes(),
        stream.deframer.status()
    });
    return true;
}
