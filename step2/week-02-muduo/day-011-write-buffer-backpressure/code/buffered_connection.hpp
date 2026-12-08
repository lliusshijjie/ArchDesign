#pragma once

#include "channel.hpp"
#include "output_buffer.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace reactor_lab {
class EventLoop;
}

namespace backpressure_lab {

struct WriteMetrics {
    std::size_t send_calls = 0;
    std::size_t direct_write_attempts = 0;
    std::size_t direct_write_skipped_while_queued = 0;
    std::size_t direct_complete = 0;
    std::size_t short_writes = 0;
    std::size_t ewouldblock_count = 0;
    std::size_t handle_write_calls = 0;
    std::size_t high_water_calls = 0;
    std::size_t write_complete_calls = 0;
    std::size_t fault_errors = 0;
    std::size_t total_bytes_sent = 0;
    std::size_t peak_output_bytes = 0;
};

class BufferedConnection {
public:
    using HighWaterMarkCallback = std::function<void(std::size_t)>;
    using WriteCompleteCallback = std::function<void()>;

    BufferedConnection(reactor_lab::EventLoop* loop,
                       int fd,
                       std::string name,
                       std::size_t high_water_mark);
    ~BufferedConnection();

    BufferedConnection(const BufferedConnection&) = delete;
    BufferedConnection& operator=(const BufferedConnection&) = delete;

    void setHighWaterMarkCallback(HighWaterMarkCallback cb) { high_water_cb_ = std::move(cb); }
    void setWriteCompleteCallback(WriteCompleteCallback cb) { write_complete_cb_ = std::move(cb); }

    void send(std::string_view data);
    void forceClose();

    bool connected() const { return connected_; }
    bool isWriting() const { return channel_.isWriting(); }
    std::size_t outputBytes() const { return output_buffer_.readableBytes(); }
    const WriteMetrics& metrics() const { return metrics_; }

private:
    void handleWrite();

    int fd_ = -1;
    bool connected_ = true;
    std::size_t high_water_mark_;
    reactor_lab::Channel channel_;
    OutputBuffer output_buffer_;
    WriteMetrics metrics_;
    HighWaterMarkCallback high_water_cb_;
    WriteCompleteCallback write_complete_cb_;
};

} // namespace backpressure_lab
