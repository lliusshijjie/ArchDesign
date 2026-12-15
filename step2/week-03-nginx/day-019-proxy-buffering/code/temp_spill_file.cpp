#include "temp_spill_file.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <unistd.h>

TempSpillFile::TempSpillFile(std::size_t max_file_size)
    : max_file_size_(max_file_size)
{
}

TempSpillFile::~TempSpillFile()
{
    closeAndUnlink();
}

bool TempSpillFile::ensureOpen()
{
    if (fd_ >= 0) {
        return true;
    }
    if (max_file_size_ == 0) {
        return false;
    }

    char tmpl[] = "/tmp/day019-spill-XXXXXX";
    const int fd = ::mkstemp(tmpl);
    if (fd < 0) {
        return false;
    }
    fd_ = fd;
    path_ = tmpl;
    return true;
}

std::size_t TempSpillFile::append(const char* data, std::size_t len)
{
    if (len == 0 || remainingCapacity() == 0 || !ensureOpen()) {
        return 0;
    }
    const std::size_t to_write = std::min(len, remainingCapacity());
    std::size_t written = 0;
    while (written < to_write) {
        const ssize_t n = ::pwrite(
            fd_,
            data + written,
            to_write - written,
            static_cast<off_t>(write_offset_ + written));
        if (n > 0) {
            written += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    write_offset_ += written;
    return written;
}

std::size_t TempSpillFile::readNext(char* out, std::size_t max_len)
{
    if (fd_ < 0 || max_len == 0 || unreadBytes() == 0) {
        return 0;
    }
    const std::size_t to_read = std::min(max_len, unreadBytes());
    std::size_t got = 0;
    while (got < to_read) {
        const ssize_t n = ::pread(
            fd_,
            out + got,
            to_read - got,
            static_cast<off_t>(read_offset_ + got));
        if (n > 0) {
            got += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    read_offset_ += got;
    return got;
}

void TempSpillFile::closeAndUnlink()
{
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (!path_.empty()) {
        ::unlink(path_.c_str());
    }
}
