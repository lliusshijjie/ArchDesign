#pragma once

#include "lab_types.hpp"

#include <cstddef>
#include <optional>
#include <vector>

class SharedDataPool {
public:
    explicit SharedDataPool(std::size_t capacity);

    std::optional<std::size_t> loanForWrite();
    void publish(std::size_t slot_index, std::size_t reader_count);
    void returnFromReader(std::size_t slot_index);

    RealtimeFrame* mutableSlot(std::size_t slot_index);
    const RealtimeFrame* constSlot(std::size_t slot_index) const;

    std::size_t freeSlots() const;
    std::size_t exhaustionCount() const;

private:
    enum class State { Free, Writer, Reader };

    struct Slot {
        State state = State::Free;
        std::size_t refcount = 0;
        RealtimeFrame frame;
    };

    std::vector<Slot> slots_;
    std::size_t exhaustions_ = 0;
};
