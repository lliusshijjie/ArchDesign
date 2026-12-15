#pragma once

#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace framed_echo {
struct ConnSnapshot;
}

namespace framed_echo::review {

class UniqueFd {
public:
    UniqueFd() = default;
    explicit UniqueFd(int fd) : fd_(fd) {}
    ~UniqueFd() { reset(); }

    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;

    UniqueFd(UniqueFd&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    UniqueFd& operator=(UniqueFd&& other) noexcept {
        if (this != &other) {
            reset();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

    int get() const { return fd_; }
    void reset(int fd = -1) {
        if (fd_ >= 0) {
            ::close(fd_);
        }
        fd_ = fd;
    }

private:
    int fd_ = -1;
};

UniqueFd connectLoopback(int port, int rcvbuf_bytes);
void sendAll(int fd, std::string_view data);
std::string makeFrame(std::string_view payload);
std::string recvFrame(int fd);
void printSnapshots(std::string_view label, const std::vector<ConnSnapshot>& snaps);

} // namespace framed_echo::review
