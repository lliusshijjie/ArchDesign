#include "incremental_dict.hpp"

#include <stdexcept>
#include <utility>

namespace archdesign {

RehashPause::RehashPause(IncrementalDict& dict) : dict_(dict) {
    dict_.pause_rehashing();
}

RehashPause::~RehashPause() { dict_.resume_rehashing(); }

void IncrementalDict::resume_rehashing() {
    if (pause_depth_ == 0) {
        throw std::logic_error("IncrementalDict: resume_rehashing without pause");
    }
    --pause_depth_;
}

std::uint64_t IncrementalDict::reverse_bits(std::uint64_t value) {
    // 等价于 Redis 那个 while 循环版的 rev()，只是把 6 层交换写死。
    value = ((value >> 1) & 0x5555555555555555ULL) | ((value & 0x5555555555555555ULL) << 1);
    value = ((value >> 2) & 0x3333333333333333ULL) | ((value & 0x3333333333333333ULL) << 2);
    value = ((value >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((value & 0x0F0F0F0F0F0F0F0FULL) << 4);
    value = ((value >> 8) & 0x00FF00FF00FF00FFULL) | ((value & 0x00FF00FF00FF00FFULL) << 8);
    value = ((value >> 16) & 0x0000FFFF0000FFFFULL) | ((value & 0x0000FFFF0000FFFFULL) << 16);
    return (value >> 32) | (value << 32);
}

std::uint64_t IncrementalDict::scan(std::uint64_t cursor,
                                    const std::function<void(const Entry&)>& visit) {
    if (size() == 0) {
        return 0;
    }
    // SCAN 期间不搬桶：否则同一条链可能在两张表里各被访问一次，
    // 或者刚被搬走的 key 从游标后面漏掉。
    const RehashPause guard(*this);

    if (!rehashing()) {
        const std::uint64_t mask0 = mask(0);
        emit_bucket(0, cursor & mask0, visit);

        // 反序二进制游标：在掩码位之外全部置 1，反向、+1、再反向。
        cursor |= ~mask0;
        cursor = reverse_bits(cursor);
        ++cursor;
        cursor = reverse_bits(cursor);
        return cursor;
    }

    // 两张表时：小表在前，大表按“同一游标的全部扩展”逐个访问。
    int small = 0;
    int large = 1;
    if (slots(small) > slots(large)) {
        std::swap(small, large);
    }
    const std::uint64_t mask_small = mask(small);
    const std::uint64_t mask_large = mask(large);

    emit_bucket(small, cursor & mask_small, visit);
    do {
        emit_bucket(large, cursor & mask_large, visit);
        cursor |= ~mask_large;
        cursor = reverse_bits(cursor);
        ++cursor;
        cursor = reverse_bits(cursor);
    } while ((cursor & (mask_small ^ mask_large)) != 0);
    return cursor;
}

void IncrementalDict::emit_bucket(int table, std::uint64_t index,
                                  const std::function<void(const Entry&)>& visit) const {
    const std::size_t slot = static_cast<std::size_t>(index);
    if (slot >= tables_[table].buckets.size()) {
        return;
    }
    for (const Entry& entry : tables_[table].buckets[slot]) {
        visit(entry);
    }
}

}  // namespace archdesign
