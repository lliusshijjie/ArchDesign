#pragma once

#include <string>

struct WorkerConfig {
    std::string version;
    int worker_processes = 1;
    int worker_shutdown_timeout_ms = 2000;
};

struct ConfigLoadResult {
    bool ok = false;
    WorkerConfig config;
    std::string error;
};

class ConfigStore {
public:
    static ConfigLoadResult loadAndValidate(const std::string& path);
};
