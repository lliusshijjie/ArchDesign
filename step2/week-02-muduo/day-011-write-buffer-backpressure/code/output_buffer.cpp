#include "output_buffer.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>

namespace backpressure_lab {

OutputBuffer::OutputBuffer(std::size_t initial_size)
    : buffer_(kCheapPrepend + initial_size),
      reader_index_(kCheapPrepend),
      writer_index_(kCheapPrepend) {}

void OutputBuffer::append(std::string_view data) {
    append(data.data(), data.size());
}

void OutputBuffer::append(const char* data, std::size_t len) {
    if (len == 0) {
        return;
    }
    ensureWritableBytes(len);
    std::memcpy(buffer_.data() + writer_index_, data, len);
    writer_index_ += len;
    peak_bytes_ = std::max(peak_bytes_, readableBytes());
}

void OutputBuffer::retrieve(std::size_t len) {
    assert(len <= readableBytes());
    if (len < readableBytes()) {
        reader_index_ += len;
    } else {
        retrieveAll();
    }
}

void OutputBuffer::retrieveAll() {
    reader_index_ = kCheapPrepend;
    writer_index_ = kCheapPrepend;
}

void OutputBuffer::ensureWritableBytes(std::size_t len) {
    if (writableBytes() < len) {
        makeSpace(len);
    }
    assert(writableBytes() >= len);
}

void OutputBuffer::makeSpace(std::size_t len) {
    if (writableBytes() + prependableBytes() < len + kCheapPrepend) {
        buffer_.resize(writer_index_ + len);
    } else {
        const std::size_t readable = readableBytes();
        std::copy(buffer_.begin() + static_cast<std::ptrdiff_t>(reader_index_),
                  buffer_.begin() + static_cast<std::ptrdiff_t>(writer_index_),
                  buffer_.begin() + static_cast<std::ptrdiff_t>(kCheapPrepend));
        reader_index_ = kCheapPrepend;
        writer_index_ = reader_index_ + readable;
    }
}

} // namespace backpressure_lab
