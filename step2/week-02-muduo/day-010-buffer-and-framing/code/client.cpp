#include "client.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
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
}
LabClient::~LabClient() { if (fd_ >= 0) ::close(fd_); }

void LabClient::sendRaw(const std::string& s) {
    if (::send(fd_, s.data(), s.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(s.size()))
        throw std::runtime_error("send failed");
}

bool LabClient::waitEof(int ms) {
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char buf[64];
    return ::recv(fd_, buf, sizeof buf, 0) == 0;
}

std::string LabClient::header(uint32_t len) {
    uint32_t be = htonl(len);
    return std::string(reinterpret_cast<const char*>(&be), 4);
}
std::string LabClient::frame(const std::string& p) {
    return header(static_cast<uint32_t>(p.size())) + p;
}
