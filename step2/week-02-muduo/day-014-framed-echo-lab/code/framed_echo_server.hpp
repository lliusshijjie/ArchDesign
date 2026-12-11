#pragma once

#include "channel.hpp"
#include "input_buffer.hpp"
#include "io_loop.hpp"
#include "length_header_codec.hpp"
#include "output_buffer.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace framed_echo {

struct ServerConfig {
    int io_threads = 2;
    std::size_t high_water_mark = 64 * 1024;
    std::size_t max_output_bytes = 256 * 1024;
    int sock_buf_bytes = 16 * 1024;
};

struct ConnSnapshot {
    std::string name;
    long accept_tid = 0;
    long io_tid = 0;
    std::size_t frames_echoed = 0;
    std::size_t current_output_bytes = 0;
    std::size_t peak_output_bytes = 0;
    std::size_t high_water_hits = 0;
    std::size_t pending_bytes_at_close = 0;
    bool closed_by_cap = false;
    bool map_erased = false;
    bool channel_removed = false;
    bool destroyed = false;
};

class FramedEchoServer;
class FramedEchoConn;
using FramedEchoConnPtr = std::shared_ptr<FramedEchoConn>;

class FramedEchoConn : public std::enable_shared_from_this<FramedEchoConn> {
public:
    FramedEchoConn(muduo_mini::IoLoop* io_loop,
                   std::string name,
                   int fd,
                   ServerConfig cfg,
                   FramedEchoServer* owner);
    ~FramedEchoConn();

    FramedEchoConn(const FramedEchoConn&) = delete;
    FramedEchoConn& operator=(const FramedEchoConn&) = delete;

    void connectEstablished();
    void connectDestroyed();

    const std::string& name() const { return name_; }
    muduo_mini::IoLoop* ioLoop() const { return io_loop_; }

private:
    void handleRead();
    void handleWrite();
    void handleClose();
    void echoFrame(const std::string& payload);
    void sendInLoop(std::string packet);

    muduo_mini::IoLoop* io_loop_;
    std::string name_;
    int fd_ = -1;
    ServerConfig cfg_;
    FramedEchoServer* owner_;

    reactor_lab::Channel channel_;
    InputBuffer input_;
    LengthHeaderCodec codec_;
    backpressure_lab::OutputBuffer output_;

    bool connected_ = false;
    bool destroyed_ = false;
    std::size_t frames_echoed_ = 0;
    std::size_t high_water_hits_ = 0;
    std::size_t pending_bytes_at_close_ = 0;
    bool closed_by_cap_ = false;
};

class FramedEchoServer {
public:
    FramedEchoServer(muduo_mini::IoLoop* base_loop, int port, ServerConfig cfg);
    ~FramedEchoServer();

    FramedEchoServer(const FramedEchoServer&) = delete;
    FramedEchoServer& operator=(const FramedEchoServer&) = delete;

    void start();
    int port() const { return port_; }
    long baseTid() const { return base_loop_->tid(); }
    std::size_t activeConnectionCount() const;

    std::vector<ConnSnapshot> snapshots() const;
    bool waitConnCount(std::size_t count, int timeout_ms) const;
    bool waitPendingBytes(const std::string& name, std::size_t min_bytes, int timeout_ms) const;
    bool waitConnDestroyed(const std::string& name, int timeout_ms) const;

private:
    friend class FramedEchoConn;

    void handleAccept();
    void removeConnection(const FramedEchoConnPtr& conn);
    void removeConnectionInLoop(const FramedEchoConnPtr& conn);

    void onEstablished(const std::string& name, long io_tid);
    void onProgress(const std::string& name,
                    std::size_t frames_echoed,
                    std::size_t current_out,
                    std::size_t peak_out,
                    std::size_t hwm_hits);
    void onClosed(const std::string& name, std::size_t pending_bytes, bool closed_by_cap);
    void onChannelRemoved(const std::string& name);
    void onDestroyed(const std::string& name);

    muduo_mini::IoLoop* base_loop_;
    ServerConfig cfg_;
    int port_ = 0;
    int listen_fd_ = -1;
    reactor_lab::Channel accept_channel_;
    muduo_mini::IoLoopThreadPool pool_;

    std::uint64_t next_conn_id_ = 0;
    mutable std::mutex map_mu_;
    std::map<std::string, FramedEchoConnPtr> connections_;

    std::mutex live_mu_;
    std::condition_variable live_cv_;
    std::size_t live_connections_ = 0;

    mutable std::mutex snap_mu_;
    mutable std::condition_variable snap_cv_;
    std::map<std::string, ConnSnapshot> snaps_;
};

} // namespace framed_echo
