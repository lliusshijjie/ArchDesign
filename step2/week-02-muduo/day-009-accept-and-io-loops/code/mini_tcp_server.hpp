#pragma once

#include "channel.hpp"
#include "io_loop.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace muduo_mini {

class MiniTcpConnection;
using MiniTcpConnectionPtr = std::shared_ptr<MiniTcpConnection>;

class MiniTcpConnection : public std::enable_shared_from_this<MiniTcpConnection> {
public:
    using ConnectionCallback = std::function<void(const MiniTcpConnectionPtr&)>;
    using MessageCallback = std::function<void(const MiniTcpConnectionPtr&, std::string&)>;
    using CloseCallback = std::function<void(const MiniTcpConnectionPtr&)>;
    using DestroyCallback = std::function<void()>;

    MiniTcpConnection(IoLoop* io_loop, std::string name, int fd);
    ~MiniTcpConnection();

    MiniTcpConnection(const MiniTcpConnection&) = delete;
    MiniTcpConnection& operator=(const MiniTcpConnection&) = delete;

    void setConnectionCallback(ConnectionCallback cb) { connection_cb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { message_cb_ = std::move(cb); }
    void setCloseCallback(CloseCallback cb) { close_cb_ = std::move(cb); }
    void setDestroyCallback(DestroyCallback cb) { destroy_cb_ = std::move(cb); }

    void connectEstablished();
    void connectDestroyed();
    void send(const std::string& data);

    const std::string& name() const { return name_; }
    IoLoop* ioLoop() const { return io_loop_; }
    bool connected() const { return connected_; }

private:
    void handleRead();
    void handleWrite();
    void handleClose();
    void sendInLoop(const std::string& data);

    IoLoop* io_loop_;
    std::string name_;
    int fd_ = -1;
    reactor_lab::Channel channel_;
    bool connected_ = false;
    bool destroyed_ = false;
    std::string out_buf_;

    ConnectionCallback connection_cb_;
    MessageCallback message_cb_;
    CloseCallback close_cb_;
    DestroyCallback destroy_cb_;
};

class MiniTcpServer {
public:
    using ThreadInitCallback = std::function<void(IoLoop*)>;
    using AcceptCallback = std::function<void(const std::string& conn_name)>;
    using ConnectionCallback = MiniTcpConnection::ConnectionCallback;
    using MessageCallback = MiniTcpConnection::MessageCallback;

    MiniTcpServer(IoLoop* base_loop, int port, std::string name);
    ~MiniTcpServer();

    MiniTcpServer(const MiniTcpServer&) = delete;
    MiniTcpServer& operator=(const MiniTcpServer&) = delete;

    void setThreadNum(int num_threads) { pool_.setThreadNum(num_threads); }
    void setThreadInitCallback(ThreadInitCallback cb) { thread_init_cb_ = std::move(cb); }
    void setAcceptCallback(AcceptCallback cb) { accept_cb_ = std::move(cb); }
    void setConnectionCallback(ConnectionCallback cb) { connection_cb_ = std::move(cb); }
    void setMessageCallback(MessageCallback cb) { message_cb_ = std::move(cb); }

    void start();

private:
    void handleAccept();
    void removeConnection(const MiniTcpConnectionPtr& conn);
    void removeConnectionInLoop(const MiniTcpConnectionPtr& conn);

    IoLoop* base_loop_;
    std::string name_;
    int listen_fd_ = -1;
    reactor_lab::Channel accept_channel_;
    IoLoopThreadPool pool_;

    std::uint64_t next_conn_id_ = 0;
    std::map<std::string, MiniTcpConnectionPtr> connections_;

    std::mutex live_mu_;
    std::condition_variable live_cv_;
    std::size_t live_connections_ = 0;

    ThreadInitCallback thread_init_cb_;
    AcceptCallback accept_cb_;
    ConnectionCallback connection_cb_;
    MessageCallback message_cb_;
};

} // namespace muduo_mini
