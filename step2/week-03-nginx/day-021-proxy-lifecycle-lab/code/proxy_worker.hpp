#pragma once

#include "proxy_config.hpp"

#include <cstdint>

enum class ProxyControlCmd : std::uint32_t {
    kQuit = 1,
    kTerminate = 2,
    kAckExiting = 3
};

struct ProxyControlMsg {
    std::uint32_t cmd = 0;
    std::uint32_t generation = 0;
    std::int32_t pid = 0;
    std::uint32_t active_conns = 0;
};

class ProxyWorker {
public:
    ProxyWorker(int listen_fd,
                int channel_fd,
                int ready_write_fd,
                std::uint32_t generation,
                ProxyConfig config);

    int run();

private:
    int listen_fd_ = -1;
    int channel_fd_ = -1;
    int ready_write_fd_ = -1;
    std::uint32_t generation_ = 0;
    ProxyConfig config_;
};
