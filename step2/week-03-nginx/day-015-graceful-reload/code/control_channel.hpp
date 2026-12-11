#pragma once

#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

enum class ControlCmd : std::uint32_t {
    kQuit = 1,
    kTerminate = 2,
    kAckExiting = 3
};

struct ControlMsg {
    std::uint32_t cmd = 0;
    std::uint32_t generation = 0;
    std::int32_t pid = 0;
    std::uint32_t active_conns = 0;
};

inline bool setNonBlocking(int fd)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

inline bool writeAll(int fd, const char* data, std::size_t len)
{
    std::size_t offset = 0;
    while (offset < len) {
        const ssize_t n = ::send(fd, data + offset, len - offset, MSG_NOSIGNAL);
        if (n > 0) {
            offset += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

inline bool sendControlMsg(int fd, const ControlMsg& msg)
{
    while (true) {
        const ssize_t n = ::send(fd, &msg, sizeof(msg), MSG_NOSIGNAL);
        if (n == static_cast<ssize_t>(sizeof(msg))) {
            return true;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}

inline bool recvControlMsg(int fd, ControlMsg& msg)
{
    while (true) {
        const ssize_t n = ::recv(fd, &msg, sizeof(msg), 0);
        if (n == static_cast<ssize_t>(sizeof(msg))) {
            return true;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
}
