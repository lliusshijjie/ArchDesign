#include "spill_file.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <unistd.h>

LazySpillFile::LazySpillFile(std::size_t max_bytes)
    : max_bytes_(max_bytes)
{
}

LazySpillFile::~LazySpillFile()
{
    cleanup();
}

std::size_t LazySpillFile::remainingCapacity() const
{
    return write_off_ < max_bytes_ ? (max_bytes_ - write_off_) : 0;
}

bool LazySpillFile::append(const char* data, std::size_t len)
{
    if (len == 0 || remainingCapacity() < len) {
        return false;
    }
    if (fd_ < 0) {
        char tmpl[] = "/tmp/day021-spill-XXXXXX";
        fd_ = ::mkstemp(tmpl);
        if (fd_ < 0) {
            return false;
        }
        path_ = tmpl;
    }
    std::size_t off = 0;
    while (off < len) {
        const ssize_t n = ::pwrite(
            fd_, data + off, len - off, static_cast<off_t>(write_off_ + off));
        if (n > 0) {
            off += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    write_off_ += len;
    return true;
}

std::size_t LazySpillFile::readNext(char* out, std::size_t max_len)
{
    if (fd_ < 0 || unreadBytes() == 0) {
        return 0;
    }
    const std::size_t to_read = std::min(max_len, unreadBytes());
    std::size_t got = 0;
    while (got < to_read) {
        const ssize_t n = ::pread(
            fd_, out + got, to_read - got, static_cast<off_t>(read_off_ + got));
        if (n > 0) {
            got += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    read_off_ += got;
    return got;
}

void LazySpillFile::cleanup()
{
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (!path_.empty()) {
        ::unlink(path_.c_str());
        path_.clear();
    }
}
