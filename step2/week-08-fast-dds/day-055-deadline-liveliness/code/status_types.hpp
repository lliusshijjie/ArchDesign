#pragma once

#include <cstdint>

enum class LivelinessKind {
    Automatic,
    ManualByParticipant,
    ManualByTopic
};

struct DeadlineStatus {
    int64_t total_count = 0;
    int64_t total_count_change = 0;
};

struct LivelinessChangedStatus {
    int alive_count = 0;
    int not_alive_count = 0;
    int alive_count_change = 0;
    int not_alive_count_change = 0;
};

struct LivelinessLostStatus {
    int64_t total_count = 0;
    int64_t total_count_change = 0;
};
