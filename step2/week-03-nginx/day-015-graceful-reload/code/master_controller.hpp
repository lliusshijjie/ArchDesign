#pragma once

#include "config_store.hpp"

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

struct WorkerRecord {
    pid_t pid = -1;
    std::uint32_t generation = 0;
    std::string config_version;
    int master_channel_fd = -1;
    bool exiting = false;
    bool alive = true;
    int exit_status = 0;
};

class MasterController {
public:
    MasterController() = default;
    ~MasterController();

    MasterController(const MasterController&) = delete;
    MasterController& operator=(const MasterController&) = delete;

    bool start(const std::string& config_path);
    bool reload(const std::string& new_config_path);
    void reapAndSupervise(bool respawn_active_crashes);
    void stopAll();

    std::uint16_t port() const { return port_; }
    std::uint32_t currentGeneration() const { return current_generation_; }
    int reloadsSucceeded() const { return reloads_succeeded_; }
    int reloadsFailed() const { return reloads_failed_; }
    int drainedWorkers() const { return drained_workers_; }
    int respawnCount() const { return respawn_count_; }
    std::vector<WorkerRecord> snapshotWorkers() const { return workers_; }
    std::vector<WorkerRecord> aliveWorkers() const;

private:
    bool createListeningSocket();
    bool spawnWorker(const WorkerConfig& cfg, std::uint32_t generation);
    bool waitForExitAck(WorkerRecord& rec, int timeout_ms);
    void handleExitedPid(pid_t pid, int status, bool respawn_active_crashes);

    int listen_fd_ = -1;
    std::uint16_t port_ = 0;
    std::uint32_t current_generation_ = 0;
    WorkerConfig active_config_;
    std::vector<WorkerRecord> workers_;
    int reloads_succeeded_ = 0;
    int reloads_failed_ = 0;
    int drained_workers_ = 0;
    int respawn_count_ = 0;
    bool stopping_ = false;
};
