#pragma once

#include "channel.hpp"
#include "input_buffer.hpp"
#include "io_loop.hpp"
#include "length_header_codec.hpp"
#include "output_buffer.hpp"
#include "server_config.hpp"

#include <cstddef>
#include <memory>
#include <string>

namespace framed_echo {

class FramedEchoServer;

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

} // namespace framed_echo
