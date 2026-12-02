#include "incremental_dict.hpp"

#include <limits>
#include <stdexcept>
#include <utility>

namespace archdesign {

IncrementalDict::IncrementalDict(std::size_t initial_slots) {
    if (initial_slots != 0) {
        tables_[0].buckets.resize(next_pow2(initial_slots));
    }
}

std::uint64_t IncrementalDict::hash(std::string_view key) {
    // FNV-1a 64：确定、便宜、分布够好。Redis 用带随机种子的 SipHash，
    // 目的是让攻击者无法构造同桶冲突（hash flooding）。
    std::uint64_t value = 1469598103934665603ULL;
    for (const unsigned char byte : key) {
        value ^= byte;
        value *= 1099511628211ULL;
    }
    return value;
}

std::size_t IncrementalDict::next_pow2(std::size_t slots) {
    std::size_t size = kMinSlots;
    while (size < slots) {
        if (size > std::numeric_limits<std::size_t>::max() / 2) {
            throw std::length_error("IncrementalDict: table size overflow");
        }
        size <<= 1;
    }
    return size;
}

std::size_t IncrementalDict::slots(int table) const {
    return tables_[table].buckets.size();
}

std::size_t IncrementalDict::used(int table) const { return tables_[table].used; }

std::uint64_t IncrementalDict::mask(int table) const {
    const std::size_t count = tables_[table].buckets.size();
    return count == 0 ? 0 : static_cast<std::uint64_t>(count - 1);
}

bool IncrementalDict::table_contains(int table, std::size_t index,
                                     std::string_view key) const {
    for (const Entry& entry : tables_[table].buckets[index]) {
        if (entry.key == key) {
            return true;
        }
    }
    return false;
}

void IncrementalDict::push_front(int table, std::size_t index, std::string key,
                                 std::string value) {
    // Redis 把新条目插到链头：刚写入的 key 更可能被马上读到。
    tables_[table].buckets[index].push_front(Entry{std::move(key), std::move(value)});
    ++tables_[table].used;
}

bool IncrementalDict::insert(std::string key, std::string value) {
    step();

    // 对应 _dictExpandIfNeeded：负载因子到 1 才扩，扩到“装得下 used+1”的 2 的幂。
    if (!rehashing() && (tables_[0].buckets.empty() || tables_[0].used >= slots(0))) {
        expand(tables_[0].used + 1);
    }

    const std::uint64_t hashed = hash(key);
    if (tables_[0].buckets.empty()) {
        // expand 失败时（极端内存情况）仍然允许直接初始化。
        tables_[0].buckets.resize(kMinSlots);
    }
    const std::size_t index0 = static_cast<std::size_t>(hashed) & mask(0);
    if (table_contains(0, index0, key)) {
        return false;
    }
    if (rehashing()) {
        const std::size_t index1 = static_cast<std::size_t>(hashed) & mask(1);
        if (table_contains(1, index1, key)) {
            return false;
        }
        push_front(1, index1, std::move(key), std::move(value));
    } else {
        push_front(0, index0, std::move(key), std::move(value));
    }
    return true;
}

IncrementalDict::Entry* IncrementalDict::find(std::string_view key) {
    if (size() == 0) {
        return nullptr;
    }
    step();

    const std::uint64_t hashed = hash(key);
    for (int table = 0; table < 2; ++table) {
        const std::size_t index = static_cast<std::size_t>(hashed) & mask(table);
        for (Entry& entry : tables_[table].buckets[index]) {
            if (entry.key == key) {
                return &entry;
            }
        }
        // 没在搬就只可能有一张表。
        if (!rehashing()) {
            break;
        }
    }
    return nullptr;
}

bool IncrementalDict::erase(std::string_view key) {
    if (size() == 0) {
        return false;
    }
    step();

    const std::uint64_t hashed = hash(key);
    for (int table = 0; table < 2; ++table) {
        std::list<Entry>& bucket =
            tables_[table].buckets[static_cast<std::size_t>(hashed) & mask(table)];
        for (auto it = bucket.begin(); it != bucket.end(); ++it) {
            if (it->key == key) {
                bucket.erase(it);
                --tables_[table].used;
                return true;
            }
        }
        if (!rehashing()) {
            break;
        }
    }
    return false;
}

}  // namespace archdesign
