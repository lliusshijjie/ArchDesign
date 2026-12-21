#include "shared_data_pool.hpp"

#include <stdexcept>

SharedDataPool::SharedDataPool(std::size_t capacity)
    : slots_(capacity)  // Fixed size for zero-copy pointer stability.
{
    if (capacity == 0) {
        throw std::invalid_argument("pool capacity must be positive");
    }
}

std::optional<std::size_t> SharedDataPool::loanForWrite()
{
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].state == State::Free) {
            slots_[i].state = State::Writer;
            slots_[i].refcount = 0;
            return i;
        }
    }
    ++exhaustions_;
    return std::nullopt;
}

void SharedDataPool::publish(std::size_t slot_index, std::size_t reader_count)
{
    Slot& slot = slots_.at(slot_index);
    if (slot.state != State::Writer) {
        throw std::logic_error("slot not owned by writer");
    }
    if (reader_count == 0) {
        slot.state = State::Free;
        slot.refcount = 0;
        return;
    }
    slot.state = State::Reader;
    slot.refcount = reader_count;
}

void SharedDataPool::returnFromReader(std::size_t slot_index)
{
    Slot& slot = slots_.at(slot_index);
    if (slot.state != State::Reader || slot.refcount == 0) {
        throw std::logic_error("invalid reader return");
    }
    --slot.refcount;
    if (slot.refcount == 0) {
        slot.state = State::Free;
    }
}

RealtimeFrame* SharedDataPool::mutableSlot(std::size_t slot_index)
{
    return &slots_.at(slot_index).frame;
}

const RealtimeFrame* SharedDataPool::constSlot(std::size_t slot_index) const
{
    return &slots_.at(slot_index).frame;
}

std::size_t SharedDataPool::freeSlots() const
{
    std::size_t free_count = 0;
    for (const auto& slot : slots_) {
        if (slot.state == State::Free) {
            ++free_count;
        }
    }
    return free_count;
}

std::size_t SharedDataPool::exhaustionCount() const
{
    return exhaustions_;
}
