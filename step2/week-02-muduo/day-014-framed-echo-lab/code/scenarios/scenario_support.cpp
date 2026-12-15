#include "scenario_support.hpp"

#include "framed_echo_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/time.h>

namespace framed_echo::review {

UniqueFd connectLoopback(int port, int rcvbuf_bytes) {
    int raw = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (raw < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    UniqueFd fd(raw);
    if (rcvbuf_bytes > 0) {
        ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &rcvbuf_bytes, sizeof(rcvbuf_bytes));
    }
    timeval tv{3, 0};
    ::setsockopt(fd.get(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = ::htons(static_cast<uint16_t>(port));
    if (::connect(fd.get(), reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        throw std::runtime_error(std::string("connect failed: ") + std::strerror(errno));
    }
    return fd;
}

void sendAll(int fd, std::string_view data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
        if (n <= 0) {
            throw std::runtime_error("send failed");
        }
        sent += static_cast<std::size_t>(n);
    }
}

static std::string recvExact(int fd, std::size_t bytes) {
    std::string out(bytes, '\0');
    std::size_t got = 0;
    while (got < bytes) {
        const ssize_t n = ::recv(fd, out.data() + got, bytes - got, 0);
        if (n <= 0) {
            throw std::runtime_error("recvExact failed");
        }
        got += static_cast<std::size_t>(n);
    }
    return out;
}

std::string makeFrame(std::string_view payload) {
    std::string out(4 + payload.size(), '\0');
    const uint32_t be_len = ::htonl(static_cast<uint32_t>(payload.size()));
    std::memcpy(out.data(), &be_len, 4);
    if (!payload.empty()) {
        std::memcpy(out.data() + 4, payload.data(), payload.size());
    }
    return out;
}

std::string recvFrame(int fd) {
    const std::string hdr = recvExact(fd, 4);
    uint32_t be_len = 0;
    std::memcpy(&be_len, hdr.data(), 4);
    const std::size_t len = ::ntohl(be_len);
    return recvExact(fd, len);
}

void printSnapshots(std::string_view label, const std::vector<ConnSnapshot>& snaps) {
    for (const auto& s : snaps) {
        std::cout << label << " conn=" << s.name
                  << " accept_tid=" << s.accept_tid
                  << " io_tid=" << s.io_tid
                  << " frames=" << s.frames_echoed
                  << " peak_out=" << s.peak_output_bytes
                  << " hwm_hits=" << s.high_water_hits
                  << " pending_at_close=" << s.pending_bytes_at_close
                  << " cap=" << s.closed_by_cap
                  << " map_erased=" << s.map_erased
                  << " ch_removed=" << s.channel_removed
                  << " destroyed=" << s.destroyed << '\n';
    }
}

} // namespace framed_echo::review
