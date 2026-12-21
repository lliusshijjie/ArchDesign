#include "loan_payload_pool.hpp"

#include <stdexcept>

LoanPayloadPool::LoanPayloadPool(std::size_t capacity)
    : slots_(capacity)  // Fixed allocation so raw pointers never invalidate.
{
    if (capacity == 0) {
        throw std::invalid_argument("pool capacity must be positive");
    }
}

std::optional<std::size_t> LoanPayloadPool::writerLoan()
{
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].state == SlotState::Free) {
            slots_[i].state = SlotState::WriterLoaned;
            slots_[i].refcount = 0;
            return i;
        }
    }
    ++exhaustion_count_;
    return std::nullopt;
}

void LoanPayloadPool::writerDiscardLoan(std::size_t slot_index)
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    Slot& slot = slots_[slot_index];
    if (slot.state != SlotState::WriterLoaned) {
        throw std::logic_error("cannot discard slot not owned by writer");
    }
    slot.state = SlotState::Free;
    slot.refcount = 0;
    ++discarded_count_;
}

void LoanPayloadPool::writerPublish(std::size_t slot_index, std::size_t reader_count)
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    Slot& slot = slots_[slot_index];
    if (slot.state != SlotState::WriterLoaned) {
        throw std::logic_error("cannot publish slot not loaned by writer");
    }
    ++published_count_;
    if (reader_count == 0) {
        slot.state = SlotState::Free;
        slot.refcount = 0;
        return;
    }
    slot.state = SlotState::ReaderLoaned;
    slot.refcount = reader_count;
}

void LoanPayloadPool::readerReturnLoan(std::size_t slot_index)
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    Slot& slot = slots_[slot_index];
    if (slot.state != SlotState::ReaderLoaned || slot.refcount == 0) {
        throw std::logic_error("invalid or duplicate reader loan return");
    }
    --slot.refcount;
    if (slot.refcount == 0) {
        slot.state = SlotState::Free;
    }
}

SampleData* LoanPayloadPool::mutableSlot(std::size_t slot_index)
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    return &slots_[slot_index].data;
}

const SampleData* LoanPayloadPool::constSlot(std::size_t slot_index) const
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    return &slots_[slot_index].data;
}

SlotSnapshot LoanPayloadPool::slotSnapshot(std::size_t slot_index) const
{
    if (slot_index >= slots_.size()) {
        throw std::out_of_range("slot index out of range");
    }
    return SlotSnapshot{slot_index, slots_[slot_index].state, slots_[slot_index].refcount};
}

PoolStats LoanPayloadPool::stats() const
{
    PoolStats st;
    st.capacity = slots_.size();
    st.published = published_count_;
    st.discarded = discarded_count_;
    st.exhaustions = exhaustion_count_;
    for (const auto& slot : slots_) {
        if (slot.state == SlotState::Free) {
            ++st.free_slots;
        } else if (slot.state == SlotState::WriterLoaned) {
            ++st.loaned_writer;
        } else {
            ++st.loaned_reader;
        }
    }
    return st;
}
