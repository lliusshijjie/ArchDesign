#pragma once

#include <cstdint>
#include <string>

enum class HistoryKind {
    KeepLast,
    KeepAll
};

struct HistoryQos {
    HistoryKind kind = HistoryKind::KeepLast;
    std::size_t depth = 1;
};

struct ResourceLimitsQos {
    std::size_t max_samples = 16;
};

struct CacheChange {
    int64_t seq = 0;
    std::string payload;
};

enum class WriteStatus {
    Ok,
    ResourceLimitReached
};

struct HistoryMetrics {
    std::size_t stored = 0;
    std::size_t evicted = 0;
    std::size_t rejected = 0;
};
