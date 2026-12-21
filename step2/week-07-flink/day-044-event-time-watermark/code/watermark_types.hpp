#pragma once

#include <cstdint>
#include <string>

struct StreamEvent {
    std::string key;
    int64_t timestamp_ms = 0;
    int64_t value = 0;
};

struct WindowPane {
    std::string key;
    int64_t start_ms = 0;
    int64_t end_ms = 0;
    int64_t sum = 0;
    std::size_t count = 0;
    bool fired = false;
};

struct WindowEmission {
    std::string key;
    int64_t start_ms = 0;
    int64_t end_ms = 0;
    int64_t sum = 0;
    std::size_t count = 0;
    bool is_late_update = false;
};

struct LateDroppedEvent {
    StreamEvent event;
    int64_t watermark_ms = 0;
};
