#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

class InputBuffer {
public:
    static constexpr size_t kCheapPrepend = 8;
    static constexpr size_t kInitialSize = 1024;

    explicit InputBuffer(size_t initialSize = kInitialSize);

    size_t readableBytes() const { return writerIndex_ - readerIndex_; }
    size_t writableBytes() const { return buffer_.size() - writerIndex_; }
    size_t prependableBytes() const { return readerIndex_; }

    const char* peek() const { return buffer_.data() + readerIndex_; }
    int32_t peekInt32() const;

    void retrieve(size_t len);
    int32_t retrieveInt32();
    void retrieveAll();
    std::string retrieveAsString(size_t len);
    std::string retrieveAllAsString();

    void append(const char* data, size_t len);
    void append(const void* data, size_t len);
    void prepend(const void* data, size_t len);

    ssize_t readFd(int fd, int* savedErrno);

private:
    void ensureWritableBytes(size_t len);
    void makeSpace(size_t len);

    std::vector<char> buffer_;
    size_t readerIndex_;
    size_t writerIndex_;
};
