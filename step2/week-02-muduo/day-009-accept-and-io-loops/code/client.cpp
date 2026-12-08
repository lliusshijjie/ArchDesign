#include "client.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <stdexcept>

LabClient::LabClient(int port) {
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0)
        throw std::runtime_error("connect failed");
    timeval tv{5, 0};
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
}

LabClient::~LabClient() {
    if (fd_ >= 0) ::close(fd_);
}

void LabClient::send(const std::string& s) {
    sentAt_ = std::chrono::steady_clock::now();
    if (::send(fd_, s.data(), s.size(), 0) != static_cast<ssize_t>(s.size()))
        throw std::runtime_error("send failed");
}

double LabClient::recvExactly(size_t n, const std::string& expect) {
    std::string got;
    char buf[256];
    while (got.size() < n) {
        ssize_t r = ::recv(fd_, buf, sizeof buf, 0);
        if (r <= 0) throw std::runtime_error("recv failed or timed out");
        got.append(buf, static_cast<size_t>(r));
    }
    if (got != expect) throw std::runtime_error("echo mismatch");
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sentAt_)
        .count();
}
