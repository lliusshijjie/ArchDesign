#include "input_buffer.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <sys/uio.h>

InputBuffer::InputBuffer(size_t initialSize)
    : buffer_(kCheapPrepend + initialSize),
      readerIndex_(kCheapPrepend),
      writerIndex_(kCheapPrepend) {
    assert(readableBytes() == 0);
    assert(writableBytes() == initialSize);
    assert(prependableBytes() == kCheapPrepend);
}

int32_t InputBuffer::peekInt32() const {
    assert(readableBytes() >= sizeof(int32_t));
    int32_t be32 = 0;
    std::memcpy(&be32, peek(), sizeof(be32));
    return static_cast<int32_t>(::ntohl(static_cast<uint32_t>(be32)));
}

void InputBuffer::retrieve(size_t len) {
    assert(len <= readableBytes());
    if (len < readableBytes()) {
        readerIndex_ += len;
    } else {
        retrieveAll();
    }
}

int32_t InputBuffer::retrieveInt32() {
    const int32_t result = peekInt32();
    retrieve(sizeof(int32_t));
    return result;
}

void InputBuffer::retrieveAll() {
    readerIndex_ = kCheapPrepend;
    writerIndex_ = kCheapPrepend;
}

std::string InputBuffer::retrieveAsString(size_t len) {
    assert(len <= readableBytes());
    std::string result(peek(), len);
    retrieve(len);
    return result;
}

std::string InputBuffer::retrieveAllAsString() {
    return retrieveAsString(readableBytes());
}

void InputBuffer::append(const char* data, size_t len) {
    if (len == 0) {
        return;
    }
    ensureWritableBytes(len);
    std::memcpy(buffer_.data() + writerIndex_, data, len);
    writerIndex_ += len;
}

void InputBuffer::append(const void* data, size_t len) {
    append(static_cast<const char*>(data), len);
}

void InputBuffer::prepend(const void* data, size_t len) {
    assert(len <= prependableBytes());
    readerIndex_ -= len;
    std::memcpy(buffer_.data() + readerIndex_, data, len);
}

ssize_t InputBuffer::readFd(int fd, int* savedErrno) {
    char extrabuf[65536];
    iovec vec[2];
    const size_t writable = writableBytes();
    vec[0].iov_base = buffer_.data() + writerIndex_;
    vec[0].iov_len = writable;
    vec[1].iov_base = extrabuf;
    vec[1].iov_len = sizeof(extrabuf);

    const int iovcnt = (writable < sizeof(extrabuf)) ? 2 : 1;
    const ssize_t n = ::readv(fd, vec, iovcnt);
    if (n < 0) {
        *savedErrno = errno;
    } else if (static_cast<size_t>(n) <= writable) {
        writerIndex_ += static_cast<size_t>(n);
    } else {
        writerIndex_ = buffer_.size();
        append(extrabuf, static_cast<size_t>(n) - writable);
    }
    return n;
}

void InputBuffer::ensureWritableBytes(size_t len) {
    if (writableBytes() < len) {
        makeSpace(len);
    }
    assert(writableBytes() >= len);
}

void InputBuffer::makeSpace(size_t len) {
    if (writableBytes() + prependableBytes() < len + kCheapPrepend) {
        buffer_.resize(writerIndex_ + len);
    } else {
        assert(kCheapPrepend < readerIndex_);
        const size_t readable = readableBytes();
        std::copy(buffer_.begin() + static_cast<std::ptrdiff_t>(readerIndex_),
                  buffer_.begin() + static_cast<std::ptrdiff_t>(writerIndex_),
                  buffer_.begin() + static_cast<std::ptrdiff_t>(kCheapPrepend));
        readerIndex_ = kCheapPrepend;
        writerIndex_ = readerIndex_ + readable;
        assert(readable == readableBytes());
    }
}
