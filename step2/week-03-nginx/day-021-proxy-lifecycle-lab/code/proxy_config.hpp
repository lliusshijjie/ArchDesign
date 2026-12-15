#pragma once

#include <cstddef>
#include <string>

struct ProxyConfig {
    std::string version;
    int worker_processes = 1;
    int worker_shutdown_timeout_ms = 2000;
    int upstream_port = 0;
    std::size_t max_mem_bytes = 16384;
    std::size_t max_temp_file_size = 262144;
    std::string required_token;
    std::string filter_tag;
};

struct ProxyConfigResult {
    bool ok = false;
    ProxyConfig config;
    std::string error;
};

class ProxyConfigStore {
public:
    static ProxyConfigResult loadAndValidate(const std::string& path);
};
