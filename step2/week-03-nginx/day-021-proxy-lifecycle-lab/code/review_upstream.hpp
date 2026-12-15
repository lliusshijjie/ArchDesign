#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

class ReviewBackendServer {
public:
    static constexpr std::size_t kLargePayloadBytes = 512 * 1024;

    ReviewBackendServer() = default;
    ~ReviewBackendServer();

    ReviewBackendServer(const ReviewBackendServer&) = delete;
    ReviewBackendServer& operator=(const ReviewBackendServer&) = delete;

    bool start();
    void stop();

    std::uint16_t port() const { return port_; }
    static std::string makeLargePayload();
    static std::uint64_t fnv1a64(const char* data,
                                 std::size_t len,
                                 std::uint64_t seed = 14695981039346656037ULL);

private:
    struct ClientSlot {
        int fd = -1;
        std::string read_buf;
        std::string write_buf;
        std::size_t write_off = 0;
        bool response_prepared = false;
    };

    void serveLoop();
    void prepareResponse(ClientSlot& slot, const std::string& large_body);

    int listen_fd_ = -1;
    int wake_fd_ = -1;
    std::uint16_t port_ = 0;
    std::atomic<bool> stop_requested_{false};
    std::thread thread_;
};

std::uint16_t reserveClosedLoopbackPort();
