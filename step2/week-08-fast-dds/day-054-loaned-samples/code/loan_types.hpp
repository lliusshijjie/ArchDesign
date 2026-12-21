#pragma once

#include <cstddef>
#include <cstdint>

enum class SlotState {
    Free,
    WriterLoaned,
    ReaderLoaned
};

struct SampleData {
    int64_t seq = 0;
    int64_t value = 0;
};

struct SlotSnapshot {
    std::size_t slot_index = 0;
    SlotState state = SlotState::Free;
    std::size_t refcount = 0;
};

struct PoolStats {
    std::size_t capacity = 0;
    std::size_t free_slots = 0;
    std::size_t loaned_writer = 0;
    std::size_t loaned_reader = 0;
    std::size_t published = 0;
    std::size_t discarded = 0;
    std::size_t exhaustions = 0;
};
