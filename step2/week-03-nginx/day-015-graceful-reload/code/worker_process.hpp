#pragma once

#include "config_store.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>

class WorkerProcess {
public:
    WorkerProcess(int listen_fd,
                  int channel_fd,
                  int ready_write_fd,
                  std::uint32_t generation,
                  WorkerConfig config);

    int run();

private:
    struct ClientConn {
        int fd = -1;
        std::string read_buf;
        bool slow_pending = false;
        std::chrono::steady_clock::time_point reply_at;
    };

    void handleChannelReadable();
    void handleAccept();
    void handleClientEvent(int fd, std::uint32_t events);
    void processClientBuffer(int fd);
    void closeClient(int fd);
    void flushDueSlowResponses(std::chrono::steady_clock::time_point now);
    int computePollTimeoutMs(std::chrono::steady_clock::time_point now) const;
    void closeAllClients();

    int listen_fd_ = -1;
    int channel_fd_ = -1;
    int ready_write_fd_ = -1;
    int epoll_fd_ = -1;
    std::uint32_t generation_ = 0;
    WorkerConfig config_;
    bool exiting_ = false;
    bool terminate_now_ = false;
    std::chrono::steady_clock::time_point shutdown_deadline_;
    std::unordered_map<int, ClientConn> conns_;
};
