#pragma once

#include <cstddef>
#include <string>

struct PipeConfig {
    std::size_t buf_size = 4096;
    std::size_t max_mem_buffers = 4;
    std::size_t max_temp_file_size = 512 * 1024;
};

struct PipeStats {
    bool ok = false;
    std::size_t total_bytes_in = 0;
    std::size_t total_bytes_out = 0;
    std::size_t peak_mem_bytes = 0;
    std::size_t temp_bytes_written = 0;
    bool temp_file_created = false;
    std::string temp_file_path;
    std::size_t downstream_eagain_count = 0;
    std::size_t upstream_read_pauses = 0;
    double upstream_done_ms = 0.0;
    double downstream_done_ms = 0.0;
};

class EventPipe {
public:
    static PipeStats run(int upstream_fd, int downstream_fd, const PipeConfig& config);
};
