#include "review_upstream.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

bool setNonBlocking(int fd)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

} // namespace

ReviewBackendServer::~ReviewBackendServer()
{
    stop();
}

std::string ReviewBackendServer::makeLargePayload()
{
    std::string out(kLargePayloadBytes, '\0');
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>('a' + ((i * 13 + (i >> 7)) % 26));
    }
    return out;
}

std::uint64_t ReviewBackendServer::fnv1a64(const char* data, std::size_t len, std::uint64_t seed)
{
    std::uint64_t h = seed;
    for (std::size_t i = 0; i < len; ++i) {
        h ^= static_cast<std::uint8_t>(data[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

bool ReviewBackendServer::start()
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
        ::listen(listen_fd_, 64) != 0) {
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
    thread_ = std::thread(&ReviewBackendServer::serveLoop, this);
    return true;
}

void ReviewBackendServer::stop()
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

void ReviewBackendServer::prepareResponse(ClientSlot& slot, const std::string& large_body)
{
    const std::size_t line_end = slot.read_buf.find("\r\n");
    const std::string req_line =
        (line_end == std::string::npos) ? slot.read_buf : slot.read_buf.substr(0, line_end);

    std::ostringstream oss;
    if (req_line.find("GET /large ") == 0) {
        oss << "HTTP/1.1 200 OK\r\n"
            << "Content-Length: " << large_body.size() << "\r\n"
            << "Connection: close\r\n\r\n";
        slot.write_buf = oss.str();
        slot.write_buf.append(large_body);
    } else if (req_line.find("GET /fast ") == 0) {
        const std::string body = "fast_ok";
        oss << "HTTP/1.1 200 OK\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        slot.write_buf = oss.str();
    } else {
        const std::string body = "not_found";
        oss << "HTTP/1.1 404 Not Found\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        slot.write_buf = oss.str();
    }
    slot.response_prepared = true;
}

void ReviewBackendServer::serveLoop()
{
    const std::string large_body = makeLargePayload();
    std::vector<ClientSlot> clients;

    while (!stop_requested_.load()) {
        std::vector<pollfd> pfds;
        pfds.reserve(2 + clients.size());
        pfds.push_back({wake_fd_, POLLIN, 0});
        pfds.push_back({listen_fd_, POLLIN, 0});
        for (const auto& c : clients) {
            short ev = c.response_prepared ? POLLOUT : POLLIN;
            pfds.push_back({c.fd, ev, 0});
        }

        const int pr = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 100);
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
                const int cfd = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
                if (cfd < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    break;
                }
                setNonBlocking(cfd);
                ClientSlot slot;
                slot.fd = cfd;
                clients.push_back(std::move(slot));
            }
        }

        for (std::size_t idx = clients.size(); idx-- > 0;) {
            const short rev = (2 + idx < pfds.size()) ? pfds[2 + idx].revents : 0;
            ClientSlot& slot = clients[idx];
            bool close_slot = false;

            if (!slot.response_prepared && (rev & POLLIN)) {
                char buf[1024];
                while (true) {
                    const ssize_t n = ::recv(slot.fd, buf, sizeof(buf), 0);
                    if (n > 0) {
                        slot.read_buf.append(buf, static_cast<std::size_t>(n));
                    } else if (n == 0) {
                        close_slot = true;
                        break;
                    } else if (errno == EINTR) {
                        continue;
                    } else {
                        break;
                    }
                }
                if (slot.read_buf.find("\r\n\r\n") != std::string::npos) {
                    prepareResponse(slot, large_body);
                }
            }

            if (slot.response_prepared) {
                while (slot.write_off < slot.write_buf.size()) {
                    const ssize_t n = ::send(
                        slot.fd,
                        slot.write_buf.data() + slot.write_off,
                        slot.write_buf.size() - slot.write_off,
                        MSG_NOSIGNAL);
                    if (n > 0) {
                        slot.write_off += static_cast<std::size_t>(n);
                    } else if (n < 0 && errno == EINTR) {
                        continue;
                    } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                        break;
                    } else {
                        close_slot = true;
                        break;
                    }
                }
                if (slot.write_off >= slot.write_buf.size()) {
                    ::shutdown(slot.fd, SHUT_WR);
                    close_slot = true;
                }
            }

            if ((rev & (POLLERR | POLLHUP)) && !slot.response_prepared) {
                close_slot = true;
            }

            if (close_slot) {
                ::close(slot.fd);
                clients.erase(clients.begin() + static_cast<std::ptrdiff_t>(idx));
            }
        }
    }

    for (const auto& c : clients) {
        ::close(c.fd);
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
