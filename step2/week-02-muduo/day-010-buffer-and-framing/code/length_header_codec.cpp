#include "length_header_codec.hpp"

#include <cstdio>
#include <utility>

LengthHeaderCodec::LengthHeaderCodec(MessageCallback cb)
    : messageCallback_(std::move(cb)) {}

void LengthHeaderCodec::onMessage(InputBuffer* buf, const ShutdownCallback& shutdownCb) const {
    while (buf->readableBytes() >= kHeaderLen) {
        const int32_t len = buf->peekInt32();
        if (len > kMaxMessageLen || len < 0) {
            std::fprintf(stderr, "ERROR Invalid length %d\n", len);
            if (shutdownCb) {
                shutdownCb();
            }
            break;
        }
        if (buf->readableBytes() >= kHeaderLen + static_cast<size_t>(len)) {
            buf->retrieve(kHeaderLen);
            std::string message = buf->retrieveAsString(static_cast<size_t>(len));
            if (messageCallback_) {
                messageCallback_(message);
            }
        } else {
            break;
        }
    }
}
