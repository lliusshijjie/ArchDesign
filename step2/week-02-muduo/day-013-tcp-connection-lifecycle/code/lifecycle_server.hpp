#pragma once

#include "channel.hpp"
#include "io_loop.hpp"
#include "output_buffer.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace lifecycle_lab {

enum class ConnState {
    kConnecting,
    kConnected,
    kDisconnecting,
    kDisconnected,
};

std::string toString(ConnState state);

struct LifecycleStep {
    std::string event;
    long tid = 0;
    ConnState state = ConnState::kConnecting;
    std::size_t output_bytes = 0;
};

class LifecycleLog {
public:
    void record(std::string event, ConnState state, std::size_t output_bytes);
    std::vector<LifecycleStep> snapshot() const;
    bool waitFor(const std::string& event, int timeout_ms);
    int indexOf(const std::string& event) const;

private:
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<LifecycleStep> steps_;
};

class LifecycleConn;
using LifecycleConnPtr = std::shared_ptr<LifecycleConn>;

class LifecycleConn : public std::enable_shared_from_this<LifecycleConn> {
public:
    using ConnectionCallback = std::function<void(const LifecycleConnPtr&)>;
    using MessageCallback = std::function<void(const LifecycleConnPtr&, std::string&)>;
    using CloseCallback = std::function<void(const LifecycleConnPtr&)>;
    using DestroyCallback = std::function<void()>;

    LifecycleConn(muduo_mini::IoLoop* io_loop,
                  std::string name,
                  int fd,
                  LifecycleLog* log);
    ~LifecycleConn();

    LifecycleConn(const LifecycleConn&) = delete;
    LifecycleConn& operator=(const LifecycleConn&) = delete;

    void setConnectionCallback(ConnectionCallback cb) { connection_cb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { message_cb_ = std::move(cb); }
    void setCloseCallback(CloseCallback cb) { close_cb_ = std::move(cb); }
    void setDestroyCallback(DestroyCallback cb) { destroy_cb_ = std::move(cb); }

    void connectEstablished();
    void connectDestroyed();
    bool send(std::string_view data);
    void shutdown();

    const std::string& name() const { return name_; }
    muduo_mini::IoLoop* ioLoop() const { return io_loop_; }
    ConnState state() const { return state_.load(); }
    bool connected() const { return state_.load() == ConnState::kConnected; }
    std::size_t ignoredSends() const { return ignored_sends_.load(); }
    std::size_t outputBytes() const { return output_.readableBytes(); }

private:
    void handleRead();
    void handleWrite();
    void handleClose();
    void sendInLoop(std::string data);
    void shutdownInLoop();

    muduo_mini::IoLoop* io_loop_;
    std::string name_;
    int fd_ = -1;
    LifecycleLog* log_;
    reactor_lab::Channel channel_;
    backpressure_lab::OutputBuffer output_;

    std::atomic<ConnState> state_{ConnState::kConnecting};
    bool destroyed_ = false;
    std::atomic<std::size_t> ignored_sends_{0};

    ConnectionCallback connection_cb_;
    MessageCallback message_cb_;
    CloseCallback close_cb_;
    DestroyCallback destroy_cb_;
};

class LifecycleServer {
public:
    using ConnectionCallback = LifecycleConn::ConnectionCallback;
    using MessageCallback = LifecycleConn::MessageCallback;

    LifecycleServer(muduo_mini::IoLoop* base_loop,
                    int port,
                    int sock_buf_bytes,
                    LifecycleLog* log);
    ~LifecycleServer();

    LifecycleServer(const LifecycleServer&) = delete;
    LifecycleServer& operator=(const LifecycleServer&) = delete;

    void setThreadNum(int num_threads) { pool_.setThreadNum(num_threads); }
    void setConnectionCallback(ConnectionCallback cb) { connection_cb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { message_cb_ = std::move(cb); }

    void start();
    std::size_t connectionMapSize() const;

private:
    void handleAccept();
    void removeConnection(const LifecycleConnPtr& conn);
    void removeConnectionInLoop(const LifecycleConnPtr& conn);

    muduo_mini::IoLoop* base_loop_;
    int sock_buf_bytes_;
    LifecycleLog* log_;
    int listen_fd_ = -1;
    reactor_lab::Channel accept_channel_;
    muduo_mini::IoLoopThreadPool pool_;

    std::uint64_t next_conn_id_ = 0;
    mutable std::mutex map_mu_;
    std::map<std::string, LifecycleConnPtr> connections_;

    std::mutex live_mu_;
    std::condition_variable live_cv_;
    std::size_t live_connections_ = 0;

    ConnectionCallback connection_cb_;
    MessageCallback message_cb_;
};

} // namespace lifecycle_lab
