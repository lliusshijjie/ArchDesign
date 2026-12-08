#pragma once

#include "input_buffer.hpp"

#include <cstdint>
#include <functional>
#include <string>

class LengthHeaderCodec {
public:
    static constexpr size_t kHeaderLen = sizeof(int32_t);
    static constexpr int32_t kMaxMessageLen = 65536;

    using MessageCallback = std::function<void(const std::string&)>;
    using ShutdownCallback = std::function<void()>;

    explicit LengthHeaderCodec(MessageCallback cb);

    void onMessage(InputBuffer* buf, const ShutdownCallback& shutdownCb) const;

private:
    MessageCallback messageCallback_;
};
