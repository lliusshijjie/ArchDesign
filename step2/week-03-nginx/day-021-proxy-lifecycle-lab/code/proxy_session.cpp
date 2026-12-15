#include "proxy_session.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <sstream>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

std::string extractHeader(const std::string& raw_req, const std::string& name)
{
    const std::string needle = name + ":";
    std::size_t pos = raw_req.find(needle);
    if (pos == std::string::npos) {
        return "";
    }
    pos += needle.size();
    while (pos < raw_req.size() && raw_req[pos] == ' ') {
        ++pos;
    }
    const std::size_t end = raw_req.find("\r\n", pos);
    return (end == std::string::npos) ? raw_req.substr(pos) : raw_req.substr(pos, end - pos);
}

} // namespace

ProxyConn::ProxyConn(int client, std::size_t max_spill)
    : client_fd(client)
    , spill(max_spill)
{
}

ProxySessionOps::ProxySessionOps(std::uint32_t generation, ProxyConfig config, EpollHooks hooks)
    : gen_(generation)
    , cfg_(std::move(config))
    , hooks_(std::move(hooks))
{
}

void ProxySessionOps::startDirectError(const std::shared_ptr<ProxyConn>& conn,
                                       int status,
                                       const std::string& reason,
                                       const std::string& body)
{
    hooks_.close_upstream(conn);
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status << " " << reason << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n"
        << "X-Proxy-Gen: " << gen_ << "\r\n"
        << "X-Config-Version: " << cfg_.version << "\r\n"
        << "X-Worker-Pid: " << ::getpid() << "\r\n"
        << "X-Filter-Tag: " << cfg_.filter_tag << "\r\n\r\n"
        << body;
    conn->direct_resp = oss.str();
    conn->direct_off = 0;
    conn->stage = ConnStage::kFlushDirectResponse;
    conn->header_sent = true;
    flushDirect(conn);
}

void ProxySessionOps::flushDirect(const std::shared_ptr<ProxyConn>& conn)
{
    while (conn->direct_off < conn->direct_resp.size()) {
        const ssize_t n = ::send(
            conn->client_fd,
            conn->direct_resp.data() + conn->direct_off,
            conn->direct_resp.size() - conn->direct_off,
            MSG_NOSIGNAL);
        if (n > 0) {
            conn->direct_off += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            hooks_.mod_fd(conn->client_fd, EPOLLOUT | EPOLLRDHUP);
            return;
        } else {
            hooks_.remove_conn(conn);
            return;
        }
    }
    ::shutdown(conn->client_fd, SHUT_WR);
    hooks_.remove_conn(conn);
}

void ProxySessionOps::handleClientFd(const std::shared_ptr<ProxyConn>& conn, std::uint32_t events)
{
    if ((events & (EPOLLERR | EPOLLHUP)) && conn->stage != ConnStage::kReadClientReq) {
        hooks_.remove_conn(conn);
        return;
    }
    if (conn->stage == ConnStage::kReadClientReq && (events & EPOLLIN)) {
        char buf[1024];
        while (true) {
            const ssize_t n = ::recv(conn->client_fd, buf, sizeof(buf), 0);
            if (n > 0) {
                conn->req_buf.append(buf, static_cast<std::size_t>(n));
            } else if (n == 0) {
                hooks_.remove_conn(conn);
                return;
            } else if (errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        if (conn->req_buf.find("\r\n\r\n") != std::string::npos) {
            if (extractHeader(conn->req_buf, "X-Auth-Token") != cfg_.required_token) {
                startDirectError(conn, 403, "Forbidden", "forbidden");
                return;
            }
            startUpstreamConnect(conn);
        }
        return;
    }
    if (conn->stage == ConnStage::kFlushDirectResponse && (events & EPOLLOUT)) {
        flushDirect(conn);
        return;
    }
    if (conn->stage == ConnStage::kPipeStream && (events & EPOLLOUT)) {
        drainToClient(conn);
    }
}

void ProxySessionOps::startUpstreamConnect(const std::shared_ptr<ProxyConn>& conn)
{
    const int ufd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (ufd < 0) {
        startDirectError(conn, 502, "Bad Gateway", "bad_gateway");
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(static_cast<std::uint16_t>(cfg_.upstream_port));

    const int rc = ::connect(ufd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    if (rc != 0 && errno != EINPROGRESS) {
        ::close(ufd);
        startDirectError(conn, 502, "Bad Gateway", "bad_gateway");
        return;
    }
    conn->upstream_fd = ufd;
    hooks_.register_fd(ufd, conn);
    if (rc == 0) {
        conn->stage = ConnStage::kSendUpstreamReq;
        hooks_.add_fd(ufd, EPOLLOUT | EPOLLIN | EPOLLRDHUP);
        sendUpstreamReq(conn);
    } else {
        conn->stage = ConnStage::kConnectUpstream;
        hooks_.add_fd(ufd, EPOLLOUT | EPOLLERR | EPOLLHUP);
    }
}

void ProxySessionOps::handleUpstreamFd(const std::shared_ptr<ProxyConn>& conn, std::uint32_t events)
{
    if (conn->stage == ConnStage::kConnectUpstream) {
        int err = 0;
        socklen_t len = sizeof(err);
        if (::getsockopt(conn->upstream_fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) {
            startDirectError(conn, 502, "Bad Gateway", "bad_gateway");
            return;
        }
        conn->stage = ConnStage::kSendUpstreamReq;
        hooks_.mod_fd(conn->upstream_fd, EPOLLOUT | EPOLLIN | EPOLLRDHUP);
    }
    if (conn->stage == ConnStage::kSendUpstreamReq && (events & EPOLLOUT)) {
        sendUpstreamReq(conn);
    }
    if ((conn->stage == ConnStage::kReadUpstreamHeader || conn->stage == ConnStage::kPipeStream) &&
        (events & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR))) {
        readUpstreamData(conn);
    }
}

void ProxySessionOps::sendUpstreamReq(const std::shared_ptr<ProxyConn>& conn)
{
    while (conn->up_send_off < conn->req_buf.size()) {
        const ssize_t n = ::send(
            conn->upstream_fd,
            conn->req_buf.data() + conn->up_send_off,
            conn->req_buf.size() - conn->up_send_off,
            MSG_NOSIGNAL);
        if (n > 0) {
            conn->up_send_off += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        } else {
            startDirectError(conn, 502, "Bad Gateway", "bad_gateway");
            return;
        }
    }
    conn->stage = ConnStage::kReadUpstreamHeader;
    hooks_.mod_fd(conn->upstream_fd, EPOLLIN | EPOLLRDHUP);
}

bool ProxySessionOps::canBufferMoreUpstream(const ProxyConn& conn) const
{
    const std::size_t in_ram = conn.queue_bytes + conn.in_flight_out.size();
    if (conn.spill.unreadBytes() > 0) {
        return conn.queue_bytes + kChunkSize <= cfg_.max_mem_bytes - kChunkSize;
    }
    return in_ram + kChunkSize <= cfg_.max_mem_bytes;
}

bool ProxySessionOps::spillOldestBodyChunk(ProxyConn& conn)
{
    if (conn.body_queue.empty() || cfg_.max_temp_file_size == 0) {
        return false;
    }
    const std::string& front = conn.body_queue.front();
    if (!conn.spill.append(front.data(), front.size())) {
        return false;
    }
    conn.queue_bytes -= front.size();
    conn.body_queue.pop_front();
    return true;
}

void ProxySessionOps::readUpstreamData(const std::shared_ptr<ProxyConn>& conn)
{
    if (conn->stage == ConnStage::kReadUpstreamHeader) {
        char buf[2048];
        bool eof = false;
        while (true) {
            const ssize_t n = ::recv(conn->upstream_fd, buf, sizeof(buf), 0);
            if (n > 0) {
                conn->up_hdr_buf.append(buf, static_cast<std::size_t>(n));
                if (conn->up_hdr_buf.find("\r\n\r\n") != std::string::npos) {
                    break;
                }
            } else if (n == 0) {
                eof = true;
                break;
            } else if (errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        const std::size_t sep = conn->up_hdr_buf.find("\r\n\r\n");
        if (sep == std::string::npos) {
            if (eof) {
                startDirectError(conn, 502, "Bad Gateway", "bad_gateway");
            }
            return;
        }
        std::ostringstream hdr;
        hdr << conn->up_hdr_buf.substr(0, sep + 2)
            << "X-Proxy-Gen: " << gen_ << "\r\n"
            << "X-Config-Version: " << cfg_.version << "\r\n"
            << "X-Worker-Pid: " << ::getpid() << "\r\n"
            << "X-Filter-Tag: " << cfg_.filter_tag << "\r\n\r\n";

        conn->in_flight_out = hdr.str();
        conn->in_flight_off = 0;
        conn->header_sent = true;
        conn->stage = ConnStage::kPipeStream;

        const std::string first_body = conn->up_hdr_buf.substr(sep + 4);
        conn->up_hdr_buf.clear();
        if (!first_body.empty()) {
            conn->queue_bytes += first_body.size();
            conn->body_queue.push_back(first_body);
        }
        if (eof) {
            conn->upstream_eof = true;
            hooks_.close_upstream(conn);
        }
        drainToClient(conn);
        if (conn->client_fd < 0 || conn->upstream_eof) {
            return;
        }
    }

    while (!conn->upstream_eof && !conn->upstream_paused && conn->upstream_fd >= 0) {
        while (!canBufferMoreUpstream(*conn)) {
            if (!spillOldestBodyChunk(*conn)) {
                conn->upstream_paused = true;
                hooks_.mod_fd(conn->upstream_fd, EPOLLRDHUP);
                drainToClient(conn);
                return;
            }
        }
        std::string chunk(kChunkSize, '\0');
        const ssize_t n = ::recv(conn->upstream_fd, &chunk[0], chunk.size(), 0);
        if (n > 0) {
            chunk.resize(static_cast<std::size_t>(n));
            conn->queue_bytes += chunk.size();
            conn->body_queue.push_back(std::move(chunk));
        } else if (n == 0) {
            conn->upstream_eof = true;
            hooks_.close_upstream(conn);
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    drainToClient(conn);
}

void ProxySessionOps::drainToClient(const std::shared_ptr<ProxyConn>& conn)
{
    while (conn->client_fd >= 0) {
        if (conn->in_flight_off >= conn->in_flight_out.size()) {
            conn->in_flight_out.clear();
            conn->in_flight_off = 0;
            if (conn->spill.unreadBytes() > 0) {
                std::string buf(kChunkSize, '\0');
                const std::size_t got = conn->spill.readNext(&buf[0], buf.size());
                buf.resize(got);
                conn->in_flight_out = std::move(buf);
            } else if (!conn->body_queue.empty()) {
                conn->in_flight_out = std::move(conn->body_queue.front());
                conn->queue_bytes -= conn->in_flight_out.size();
                conn->body_queue.pop_front();
            } else {
                break;
            }
        }

        while (conn->in_flight_off < conn->in_flight_out.size()) {
            const ssize_t n = ::send(
                conn->client_fd,
                conn->in_flight_out.data() + conn->in_flight_off,
                conn->in_flight_out.size() - conn->in_flight_off,
                MSG_NOSIGNAL);
            if (n > 0) {
                conn->in_flight_off += static_cast<std::size_t>(n);
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                hooks_.mod_fd(conn->client_fd, EPOLLOUT | EPOLLRDHUP);
                resumeUpstreamIfReady(conn);
                return;
            } else {
                hooks_.remove_conn(conn);
                return;
            }
        }
    }

    if (conn->upstream_eof && conn->in_flight_out.empty() &&
        conn->spill.unreadBytes() == 0 && conn->body_queue.empty()) {
        ::shutdown(conn->client_fd, SHUT_WR);
        hooks_.remove_conn(conn);
        return;
    }
    hooks_.mod_fd(conn->client_fd, EPOLLRDHUP);
    resumeUpstreamIfReady(conn);
}

void ProxySessionOps::resumeUpstreamIfReady(const std::shared_ptr<ProxyConn>& conn)
{
    if (conn->upstream_paused && !conn->upstream_eof && conn->upstream_fd >= 0 &&
        canBufferMoreUpstream(*conn)) {
        conn->upstream_paused = false;
        hooks_.mod_fd(conn->upstream_fd, EPOLLIN | EPOLLRDHUP);
    }
}
