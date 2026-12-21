#pragma once

#include "loan_types.hpp"

#include <cstddef>
#include <optional>
#include <vector>

class LoanPayloadPool {
public:
    explicit LoanPayloadPool(std::size_t capacity);

    std::optional<std::size_t> writerLoan();
    void writerDiscardLoan(std::size_t slot_index);
    void writerPublish(std::size_t slot_index, std::size_t reader_count);
    void readerReturnLoan(std::size_t slot_index);

    SampleData* mutableSlot(std::size_t slot_index);
    const SampleData* constSlot(std::size_t slot_index) const;

    SlotSnapshot slotSnapshot(std::size_t slot_index) const;
    PoolStats stats() const;

private:
    struct Slot {
        SlotState state = SlotState::Free;
        std::size_t refcount = 0;
        SampleData data;
    };

    std::vector<Slot> slots_;
    std::size_t published_count_ = 0;
    std::size_t discarded_count_ = 0;
    std::size_t exhaustion_count_ = 0;
};
