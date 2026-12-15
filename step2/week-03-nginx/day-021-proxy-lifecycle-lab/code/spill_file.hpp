#pragma once

#include <cstddef>
#include <string>

class LazySpillFile {
public:
    explicit LazySpillFile(std::size_t max_bytes);
    ~LazySpillFile();

    LazySpillFile(const LazySpillFile&) = delete;
    LazySpillFile& operator=(const LazySpillFile&) = delete;

    std::size_t remainingCapacity() const;
    std::size_t unreadBytes() const { return write_off_ - read_off_; }

    bool append(const char* data, std::size_t len);
    std::size_t readNext(char* out, std::size_t max_len);
    void cleanup();

private:
    int fd_ = -1;
    std::size_t max_bytes_ = 0;
    std::size_t write_off_ = 0;
    std::size_t read_off_ = 0;
    std::string path_;
};
