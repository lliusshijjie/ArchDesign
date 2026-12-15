#pragma once

#include <cstddef>
#include <string>

class TempSpillFile {
public:
    explicit TempSpillFile(std::size_t max_file_size);
    ~TempSpillFile();

    TempSpillFile(const TempSpillFile&) = delete;
    TempSpillFile& operator=(const TempSpillFile&) = delete;

    std::size_t append(const char* data, std::size_t len);
    std::size_t readNext(char* out, std::size_t max_len);
    void closeAndUnlink();

    bool created() const { return fd_ >= 0 || !path_.empty(); }
    const std::string& path() const { return path_; }
    std::size_t bytesWritten() const { return write_offset_; }
    std::size_t unreadBytes() const { return write_offset_ - read_offset_; }
    std::size_t remainingCapacity() const
    {
        return write_offset_ < max_file_size_ ? (max_file_size_ - write_offset_) : 0;
    }

private:
    bool ensureOpen();

    int fd_ = -1;
    std::size_t max_file_size_ = 0;
    std::size_t write_offset_ = 0;
    std::size_t read_offset_ = 0;
    std::string path_;
};
