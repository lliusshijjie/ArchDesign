#include "mock_upstreams.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {

bool writeAllSock(int fd, const std::string& data)
{
    std::size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = ::send(fd, data.data() + off, data.size() - off, MSG_NOSIGNAL);
        if (n > 0) {
            off += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

} // namespace

MockUpstreamServer::MockUpstreamServer(MockUpstreamMode mode, std::string body_tag)
    : mode_(mode)
    , body_tag_(std::move(body_tag))
{
}

MockUpstreamServer::~MockUpstreamServer()
{
    stop();
}

bool MockUpstreamServer::start()
{
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        return false;
    }

    int yes = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(listen_fd_, 32) != 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    socklen_t len = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }
    port_ = ntohs(addr.sin_port);

    wake_fd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wake_fd_ < 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    stop_requested_.store(false);
    thread_ = std::thread(&MockUpstreamServer::serveLoop, this);
    return true;
}

void MockUpstreamServer::stop()
{
    if (stop_requested_.exchange(true)) {
        return;
    }
    if (wake_fd_ >= 0) {
        std::uint64_t one = 1;
        const ssize_t ignored = ::write(wake_fd_, &one, sizeof(one));
        (void)ignored;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (wake_fd_ >= 0) {
        ::close(wake_fd_);
        wake_fd_ = -1;
    }
}

void MockUpstreamServer::serveLoop()
{
    std::vector<int> held_clients;

    while (!stop_requested_.load()) {
        pollfd pfds[2]{};
        pfds[0].fd = wake_fd_;
        pfds[0].events = POLLIN;
        pfds[1].fd = listen_fd_;
        pfds[1].events = POLLIN;

        const int pr = ::poll(pfds, 2, 100);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (stop_requested_.load()) {
            break;
        }

        if (pfds[1].revents & POLLIN) {
            while (true) {
                const int client = ::accept4(listen_fd_, nullptr, nullptr, SOCK_CLOEXEC);
                if (client < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                accepted_connections_.fetch_add(1);
                if (mode_ == MockUpstreamMode::kHealthy) {
                    respondClient(client);
                    ::close(client);
                } else {
                    respondClient(client);
                    held_clients.push_back(client);
                }
            }
        }
    }

    for (int fd : held_clients) {
        ::close(fd);
    }
}

void MockUpstreamServer::respondClient(int fd)
{
    // Read incoming HTTP request headers cleanly before sending or stalling.
    std::string req;
    char buf[512];
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;
    while (req.find("\r\n\r\n") == std::string::npos) {
        if (::poll(&pfd, 1, 200) <= 0) {
            break;
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        req.append(buf, static_cast<std::size_t>(n));
    }

    if (mode_ == MockUpstreamMode::kHealthy) {
        std::ostringstream oss;
        oss << "HTTP/1.1 200 OK\r\n"
            << "Content-Length: " << body_tag_.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << body_tag_;
        writeAllSock(fd, oss.str());
        ::shutdown(fd, SHUT_WR);
    } else if (mode_ == MockUpstreamMode::kHangMidBody) {
        // Promise 100 bytes in Content-Length, send only 16 bytes, then hold connection open silently.
        const std::string partial = "PARTIAL_16_BYTES";
        std::ostringstream oss;
        oss << "HTTP/1.1 200 OK\r\n"
            << "Content-Length: 100\r\n"
            << "Connection: close\r\n\r\n"
            << partial;
        writeAllSock(fd, oss.str());
    }
}

std::uint16_t reserveClosedLoopbackPort()
{
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return 0;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    std::uint16_t port = 0;
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
        socklen_t len = sizeof(addr);
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
            port = ntohs(addr.sin_port);
        }
    }
    ::close(fd);
    return port;
}
