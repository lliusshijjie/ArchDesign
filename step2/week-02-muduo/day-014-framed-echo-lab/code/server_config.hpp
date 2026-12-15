#pragma once

#include <cstddef>

namespace framed_echo {

struct ServerConfig {
    int io_threads = 2;
    std::size_t high_water_mark = 64 * 1024;
    std::size_t max_output_bytes = 256 * 1024;
    int sock_buf_bytes = 16 * 1024;
};

} // namespace framed_echo
