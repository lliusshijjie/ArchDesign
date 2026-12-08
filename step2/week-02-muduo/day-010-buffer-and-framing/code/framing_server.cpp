#include "framing_server.hpp"

#include "channel.hpp"
#include "event_loop.hpp"
#include "input_buffer.hpp"
#include "length_header_codec.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <map>
#include <memory>
#include <netinet/in.h>
#include <stdexcept>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

void Probe::addRead(ReadRecord r) {
    { std::lock_guard lk(mu_); reads_.push_back(std::move(r)); }
    cv_.notify_all();
}
void Probe::markClosed() {
    { std::lock_guard lk(mu_); closed_ = true; }
    cv_.notify_all();
}
bool Probe::waitReads(size_t n, int ms) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return reads_.size() >= n; });
}
bool Probe::waitClosed(int ms) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, std::chrono::milliseconds(ms), [&] { return closed_; });
}
std::vector<ReadRecord> Probe::reads() const {
    std::lock_guard lk(mu_);
    return reads_;
}

namespace {

int createListenSocket(int* outPort) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        throw std::runtime_error(std::string("socket failed: ") + std::strerror(errno));
    }
    int opt = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("bind failed: ") + std::strerror(errno));
    }
    if (::listen(fd, 16) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("listen failed: ") + std::strerror(errno));
    }
    socklen_t n = sizeof a;
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n) < 0) {
        ::close(fd);
        throw std::runtime_error(std::string("getsockname failed: ") + std::strerror(errno));
    }
    *outPort = ::ntohs(a.sin_port);
    return fd;
}

struct FramedConn {
    FramedConn(reactor_lab::EventLoop* loop, int sock_fd)
        : fd(sock_fd), channel(loop, sock_fd, "framed-conn") {}

    ~FramedConn() {
        if (channel.index() != reactor_lab::Channel::kNew) {
            if (!channel.isNoneEvent()) {
                channel.disableAll();
            }
            channel.remove();
        }
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    int fd = -1;
    InputBuffer input;
    reactor_lab::Channel channel;
    bool closed = false;
};

void closeChannelAndFd(reactor_lab::Channel& ch, int& fd) {
    if (ch.index() != reactor_lab::Channel::kNew) {
        if (!ch.isNoneEvent()) {
            ch.disableAll();
        }
        ch.remove();
    }
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

void runFramedServer(Probe& probe, const std::function<void(int)>& driver) {
    int port = 0;
    int listen_fd = createListenSocket(&port);
    int wakeup_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeup_fd < 0) {
        ::close(listen_fd);
        throw std::runtime_error(std::string("eventfd failed: ") + std::strerror(errno));
    }

    reactor_lab::EventLoop loop;
    reactor_lab::Channel accept_ch(&loop, listen_fd, "acceptor");
    reactor_lab::Channel wakeup_ch(&loop, wakeup_fd, "wakeup");
    std::map<int, std::unique_ptr<FramedConn>> conns;
    std::atomic<bool> quit{false};

    ReadRecord current;
    LengthHeaderCodec codec([&current](const std::string& msg) {
        current.frames.push_back(msg);
    });

    wakeup_ch.setReadCallback([&]() {
        std::uint64_t one = 0;
        const ssize_t n = ::read(wakeup_fd, &one, sizeof(one));
        (void)n;
    });
    wakeup_ch.enableReading();

    accept_ch.setReadCallback([&]() {
        sockaddr_in peer{};
        socklen_t len = sizeof(peer);
        const int conn_fd = ::accept4(
            listen_fd, reinterpret_cast<sockaddr*>(&peer), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (conn_fd < 0) {
            return;
        }

        auto conn = std::make_unique<FramedConn>(&loop, conn_fd);
        FramedConn* raw = conn.get();
        raw->channel.setReadCallback([&, raw]() {
            int savedErrno = 0;
            current = ReadRecord{};
            const ssize_t n = raw->input.readFd(raw->fd, &savedErrno);
            if (n > 0) {
                current.before = raw->input.readableBytes();
                codec.onMessage(&raw->input, [raw]() { ::shutdown(raw->fd, SHUT_WR); });
                current.after = raw->input.readableBytes();
                probe.addRead(std::move(current));
            } else if (n == 0) {
                raw->channel.disableAll();
                raw->closed = true;
                probe.markClosed();
            } else if (savedErrno != EAGAIN && savedErrno != EWOULDBLOCK) {
                raw->channel.disableAll();
                raw->closed = true;
                probe.markClosed();
            }
        });
        raw->channel.enableReading();
        conns.emplace(conn_fd, std::move(conn));
    });
    accept_ch.enableReading();

    std::exception_ptr failure;
    std::thread client([&]() {
        try {
            driver(port);
        } catch (...) {
            failure = std::current_exception();
        }
        quit.store(true);
        std::uint64_t one = 1;
        const ssize_t n = ::write(wakeup_fd, &one, sizeof(one));
        (void)n;
    });

    while (!quit.load()) {
        loop.runOnce(1000);
        for (auto it = conns.begin(); it != conns.end();) {
            if (it->second->closed) {
                it = conns.erase(it);
            } else {
                ++it;
            }
        }
    }

    client.join();
    conns.clear();
    closeChannelAndFd(accept_ch, listen_fd);
    closeChannelAndFd(wakeup_ch, wakeup_fd);

    if (failure) {
        std::rethrow_exception(failure);
    }
}
