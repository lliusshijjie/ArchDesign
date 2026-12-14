#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

enum class MockUpstreamMode {
    kHealthy,
    kHangBeforeHeader,
    kHangMidBody
};

class MockUpstreamServer {
public:
    MockUpstreamServer(MockUpstreamMode mode, std::string body_tag);
    ~MockUpstreamServer();

    MockUpstreamServer(const MockUpstreamServer&) = delete;
    MockUpstreamServer& operator=(const MockUpstreamServer&) = delete;

    bool start();
    void stop();

    std::uint16_t port() const { return port_; }
    int acceptedConnections() const { return accepted_connections_.load(); }

private:
    void serveLoop();
    void respondClient(int fd);

    MockUpstreamMode mode_;
    std::string body_tag_;
    int listen_fd_ = -1;
    int wake_fd_ = -1;
    std::uint16_t port_ = 0;
    std::atomic<bool> stop_requested_{false};
    std::atomic<int> accepted_connections_{0};
    std::thread thread_;
};

std::uint16_t reserveClosedLoopbackPort();
