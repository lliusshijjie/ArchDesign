#include "upstream_proxy.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

bool setNonBlocking(int fd)
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool sendAllLoop(int fd, const char* data, std::size_t len)
{
    std::size_t off = 0;
    while (off < len) {
        const ssize_t n = ::send(fd, data + off, len - off, MSG_NOSIGNAL);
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

bool readDownstreamRequest(int fd, std::string& req_out)
{
    req_out.clear();
    char buf[1024];
    pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;
    while (req_out.find("\r\n\r\n") == std::string::npos) {
        const int pr = ::poll(&pfd, 1, 1000);
        if (pr <= 0) {
            return false;
        }
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            return false;
        }
        req_out.append(buf, static_cast<std::size_t>(n));
    }
    return true;
}

int parseContentLength(const std::string& headers)
{
    const std::string key = "Content-Length:";
    const std::size_t pos = headers.find(key);
    if (pos == std::string::npos) {
        return -1;
    }
    std::size_t start = pos + key.size();
    while (start < headers.size() && headers[start] == ' ') {
        ++start;
    }
    std::size_t end = headers.find("\r\n", start);
    if (end == std::string::npos) {
        end = headers.size();
    }
    try {
        return std::stoi(headers.substr(start, end - start));
    } catch (...) {
        return -1;
    }
}

int parseStatusCode(const std::string& headers)
{
    const std::size_t sp1 = headers.find(' ');
    if (sp1 == std::string::npos) {
        return 502;
    }
    try {
        return std::stoi(headers.substr(sp1 + 1, 3));
    } catch (...) {
        return 502;
    }
}

void sendErrorResponse(int downstream_fd, int status_code, const std::string& text)
{
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status_code << " " << text << "\r\n"
        << "Content-Length: " << text.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << text;
    const std::string payload = oss.str();
    sendAllLoop(downstream_fd, payload.data(), payload.size());
}

class ProxySession {
public:
    ProxySession(int downstream_fd,
                 std::vector<UpstreamPeer> peers,
                 ProxyPolicy policy,
                 std::string upstream_req)
        : downstream_fd_(downstream_fd)
        , peers_(std::move(peers))
        , policy_(policy)
        , upstream_req_(std::move(upstream_req))
    {
    }

    ~ProxySession()
    {
        closeUpstream();
        if (epoll_fd_ >= 0) {
            ::close(epoll_fd_);
            epoll_fd_ = -1;
        }
    }

    ProxyOutcome execute()
    {
        epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
        if (epoll_fd_ < 0 || peers_.empty()) {
            outcome_.http_status = 502;
            outcome_.ended_layer = "upstream_connect";
            outcome_.last_error = "epoll_create1 or empty upstream peers";
            sendErrorResponse(downstream_fd_, 502, "Bad Gateway");
            return outcome_;
        }

        if (!startNextPeer()) {
            return outcome_;
        }

        epoll_event events[8];
        while (state_ != UpstreamState::kDone && state_ != UpstreamState::kFailed) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline_) {
                handleTimeout();
                continue;
            }
            const int remain_ms = std::max(
                1,
                static_cast<int>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(deadline_ - now).count()));

            const int n = ::epoll_wait(epoll_fd_, events, 8, remain_ms);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                failSession("epoll_error", 502, "upstream_connect");
                break;
            }
            if (n == 0) {
                handleTimeout();
                continue;
            }

            for (int i = 0; i < n; ++i) {
                if (events[i].data.fd == upstream_fd_) {
                    handleUpstreamEvent(events[i].events);
                }
            }
        }
        return outcome_;
    }

private:
    bool setUpstreamEvents(std::uint32_t ev_mask, int op)
    {
        epoll_event ev{};
        ev.events = ev_mask;
        ev.data.fd = upstream_fd_;
        return ::epoll_ctl(epoll_fd_, op, upstream_fd_, &ev) == 0;
    }

    void closeUpstream()
    {
        if (upstream_fd_ >= 0) {
            if (epoll_fd_ >= 0) {
                ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, upstream_fd_, nullptr);
            }
            ::close(upstream_fd_);
            upstream_fd_ = -1;
        }
    }

    bool startNextPeer()
    {
        while (next_peer_idx_ < peers_.size()) {
            closeUpstream();
            const UpstreamPeer& peer = peers_[next_peer_idx_++];
            ++outcome_.attempts;
            outcome_.selected_peer = peer.name;
            send_offset_ = 0;
            upstream_buf_.clear();
            expected_content_length_ = -1;

            upstream_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (upstream_fd_ < 0) {
                outcome_.last_error = "socket_failed";
                continue;
            }

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(peer.port);

            const int rc = ::connect(upstream_fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
            if (rc == 0) {
                setNonBlocking(upstream_fd_);
                state_ = UpstreamState::kSendingRequest;
                deadline_ = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(policy_.send_timeout_ms);
                setUpstreamEvents(EPOLLOUT | EPOLLIN, EPOLL_CTL_ADD);
                return true;
            }

            if (errno == EINPROGRESS) {
                state_ = UpstreamState::kConnecting;
                deadline_ = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(policy_.connect_timeout_ms);
                setUpstreamEvents(EPOLLOUT | EPOLLERR | EPOLLHUP, EPOLL_CTL_ADD);
                return true;
            }

            outcome_.last_error = std::strerror(errno);
            closeUpstream();
            if (!policy_.retry_on_error) {
                break;
            }
        }

        failSession(outcome_.last_error.empty() ? "connect_failed" : outcome_.last_error,
                    502,
                    "upstream_connect");
        return false;
    }

    bool canRetry(bool is_timeout)
    {
        if (outcome_.header_sent) {
            outcome_.retried_after_header_blocked = true;
            return false;
        }
        if (next_peer_idx_ >= peers_.size()) {
            return false;
        }
        return is_timeout ? policy_.retry_on_timeout : policy_.retry_on_error;
    }

    void handleUpstreamEvent(std::uint32_t events)
    {
        if (state_ == UpstreamState::kConnecting) {
            int so_err = 0;
            socklen_t len = sizeof(so_err);
            if (::getsockopt(upstream_fd_, SOL_SOCKET, SO_ERROR, &so_err, &len) != 0 || so_err != 0) {
                outcome_.last_error = (so_err != 0) ? std::strerror(so_err) : "so_error";
                if (canRetry(false)) {
                    startNextPeer();
                } else {
                    failSession(outcome_.last_error, 502, "upstream_connect");
                }
                return;
            }
            state_ = UpstreamState::kSendingRequest;
            deadline_ = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(policy_.send_timeout_ms);
            setUpstreamEvents(EPOLLOUT | EPOLLIN, EPOLL_CTL_MOD);
        }

        if (state_ == UpstreamState::kSendingRequest && (events & EPOLLOUT)) {
            while (send_offset_ < upstream_req_.size()) {
                const ssize_t n = ::send(
                    upstream_fd_,
                    upstream_req_.data() + send_offset_,
                    upstream_req_.size() - send_offset_,
                    MSG_NOSIGNAL);
                if (n > 0) {
                    send_offset_ += static_cast<std::size_t>(n);
                } else if (n < 0 && errno == EINTR) {
                    continue;
                } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                    return;
                } else {
                    if (canRetry(false)) {
                        startNextPeer();
                    } else {
                        failSession("send_failed", 502, "upstream_send_request");
                    }
                    return;
                }
            }
            state_ = UpstreamState::kReadingHeader;
            deadline_ = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(policy_.read_timeout_ms);
            setUpstreamEvents(EPOLLIN | EPOLLRDHUP, EPOLL_CTL_MOD);
        }

        if ((state_ == UpstreamState::kReadingHeader || state_ == UpstreamState::kStreamingBody) &&
            (events & (EPOLLIN | EPOLLHUP | EPOLLERR | EPOLLRDHUP))) {
            readUpstreamBytes();
        }
    }

    void readUpstreamBytes()
    {
        char buf[1024];
        bool eof = false;
        while (true) {
            const ssize_t n = ::recv(upstream_fd_, buf, sizeof(buf), 0);
            if (n > 0) {
                upstream_buf_.append(buf, static_cast<std::size_t>(n));
                deadline_ = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(policy_.read_timeout_ms);
            } else if (n == 0) {
                eof = true;
                break;
            } else {
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                }
                if (!outcome_.header_sent && canRetry(false)) {
                    startNextPeer();
                } else if (outcome_.header_sent) {
                    failPostHeader("recv_error", "upstream_read_body");
                } else {
                    failSession(std::strerror(errno), 502, "upstream_read_header");
                }
                return;
            }
        }

        if (state_ == UpstreamState::kReadingHeader) {
            const std::size_t hdr_end = upstream_buf_.find("\r\n\r\n");
            if (hdr_end != std::string::npos) {
                const std::string header_block = upstream_buf_.substr(0, hdr_end + 4);
                const std::string body_part = upstream_buf_.substr(hdr_end + 4);
                upstream_buf_.clear();

                outcome_.http_status = parseStatusCode(header_block);
                expected_content_length_ = parseContentLength(header_block);
                sendAllLoop(downstream_fd_, header_block.data(), header_block.size());
                outcome_.header_sent = true;

                if (!body_part.empty()) {
                    sendAllLoop(downstream_fd_, body_part.data(), body_part.size());
                    outcome_.body_bytes_forwarded += body_part.size();
                }

                state_ = UpstreamState::kStreamingBody;
            } else if (eof) {
                if (canRetry(false)) {
                    startNextPeer();
                } else {
                    failSession("premature_eof_before_header", 502, "upstream_read_header");
                }
                return;
            }
        } else if (state_ == UpstreamState::kStreamingBody && !upstream_buf_.empty()) {
            sendAllLoop(downstream_fd_, upstream_buf_.data(), upstream_buf_.size());
            outcome_.body_bytes_forwarded += upstream_buf_.size();
            upstream_buf_.clear();
        }

        if (state_ == UpstreamState::kStreamingBody) {
            const bool length_satisfied = (expected_content_length_ >= 0 &&
                outcome_.body_bytes_forwarded >= static_cast<std::size_t>(expected_content_length_));
            if (length_satisfied || (eof && expected_content_length_ < 0)) {
                outcome_.ended_layer = "completed";
                state_ = UpstreamState::kDone;
                return;
            }
            if (eof) {
                failPostHeader("premature_eof_mid_body", "upstream_read_body");
            }
        }
    }

    void handleTimeout()
    {
        if (state_ == UpstreamState::kConnecting) {
            if (canRetry(true)) {
                startNextPeer();
            } else {
                failSession("connect_timeout", 504, "upstream_connect");
            }
            return;
        }
        if (state_ == UpstreamState::kSendingRequest) {
            if (canRetry(true)) {
                startNextPeer();
            } else {
                failSession("send_timeout", 504, "upstream_send_request");
            }
            return;
        }
        if (state_ == UpstreamState::kReadingHeader) {
            if (canRetry(true)) {
                startNextPeer();
            } else {
                failSession("header_read_timeout", 504, "upstream_read_header");
            }
            return;
        }
        if (state_ == UpstreamState::kStreamingBody) {
            // Once header_sent is true, NGINX never retries next upstream and never emits 504.
            outcome_.retried_after_header_blocked = true;
            failPostHeader("body_read_timeout", "upstream_read_body");
        }
    }

    void failSession(const std::string& err, int status, const std::string& layer)
    {
        outcome_.last_error = err;
        outcome_.http_status = status;
        outcome_.ended_layer = layer;
        if (!outcome_.header_sent) {
            sendErrorResponse(downstream_fd_, status, status == 504 ? "Gateway Timeout" : "Bad Gateway");
        }
        state_ = UpstreamState::kFailed;
    }

    void failPostHeader(const std::string& err, const std::string& layer)
    {
        outcome_.last_error = err;
        outcome_.ended_layer = layer;
        state_ = UpstreamState::kFailed;
    }

    int downstream_fd_ = -1;
    std::vector<UpstreamPeer> peers_;
    ProxyPolicy policy_;
    std::string upstream_req_;

    int epoll_fd_ = -1;
    int upstream_fd_ = -1;
    std::size_t next_peer_idx_ = 0;
    std::size_t send_offset_ = 0;
    std::string upstream_buf_;
    int expected_content_length_ = -1;
    UpstreamState state_ = UpstreamState::kConnecting;
    std::chrono::steady_clock::time_point deadline_;
    ProxyOutcome outcome_;
};

} // namespace

ProxyOutcome runSingleProxyExchange(int downstream_fd,
                                    const std::vector<UpstreamPeer>& peers,
                                    const ProxyPolicy& policy)
{
    std::string client_req;
    if (!readDownstreamRequest(downstream_fd, client_req)) {
        ProxyOutcome err;
        err.http_status = 400;
        err.ended_layer = "downstream_read";
        err.last_error = "bad_request";
        sendErrorResponse(downstream_fd, 400, "Bad Request");
        return err;
    }

    ProxySession session(downstream_fd, peers, policy, client_req);
    return session.execute();
}
