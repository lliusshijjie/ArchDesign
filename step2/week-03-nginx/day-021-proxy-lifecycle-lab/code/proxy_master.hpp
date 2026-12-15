#pragma once

#include "proxy_config.hpp"

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

struct ProxyWorkerRecord {
    pid_t pid = -1;
    std::uint32_t generation = 0;
    std::string config_version;
    int master_channel_fd = -1;
    bool exiting = false;
    bool alive = true;
    int exit_status = 0;
};

class ProxyMaster {
public:
    ProxyMaster() = default;
    ~ProxyMaster();

    ProxyMaster(const ProxyMaster&) = delete;
    ProxyMaster& operator=(const ProxyMaster&) = delete;

    bool start(const std::string& config_path);
    bool reload(const std::string& new_config_path);
    void reapExited();
    void stopAll();

    std::uint16_t port() const { return port_; }
    std::uint32_t currentGeneration() const { return current_generation_; }
    int reloadsFailed() const { return reloads_failed_; }
    int drainedWorkers() const { return drained_workers_; }
    std::vector<ProxyWorkerRecord> aliveWorkers() const;
    std::vector<ProxyWorkerRecord> snapshotWorkers() const { return workers_; }

private:
    bool createListeningSocket();
    bool spawnWorker(const ProxyConfig& cfg, std::uint32_t generation);
    bool waitForExitAck(ProxyWorkerRecord& rec, int timeout_ms);
    void handleExitedPid(pid_t pid, int status);

    int listen_fd_ = -1;
    std::uint16_t port_ = 0;
    std::uint32_t current_generation_ = 0;
    ProxyConfig active_config_;
    std::vector<ProxyWorkerRecord> workers_;
    int reloads_failed_ = 0;
    int drained_workers_ = 0;
    bool stopping_ = false;
};
