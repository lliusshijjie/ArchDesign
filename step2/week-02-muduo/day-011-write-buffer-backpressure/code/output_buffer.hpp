#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

namespace backpressure_lab {

class OutputBuffer {
public:
    static constexpr std::size_t kCheapPrepend = 8;
    static constexpr std::size_t kInitialSize = 1024;

    explicit OutputBuffer(std::size_t initial_size = kInitialSize);

    std::size_t readableBytes() const { return writer_index_ - reader_index_; }
    std::size_t writableBytes() const { return buffer_.size() - writer_index_; }
    std::size_t prependableBytes() const { return reader_index_; }
    std::size_t peakBytes() const { return peak_bytes_; }

    const char* peek() const { return buffer_.data() + reader_index_; }

    void append(std::string_view data);
    void append(const char* data, std::size_t len);
    void retrieve(std::size_t len);
    void retrieveAll();

private:
    void ensureWritableBytes(std::size_t len);
    void makeSpace(std::size_t len);

    std::vector<char> buffer_;
    std::size_t reader_index_;
    std::size_t writer_index_;
    std::size_t peak_bytes_ = 0;
};

} // namespace backpressure_lab
